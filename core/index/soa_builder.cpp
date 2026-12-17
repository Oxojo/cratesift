#include "core/index/soa_builder.hpp"

#include "core/common/paths.hpp"
#include "core/index/database.hpp"
#include "core/index/soa_format.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace cratesift {

namespace {

class ByteWriter {
public:
    explicit ByteWriter(size_t reserve_bytes) { bytes_.reserve(reserve_bytes); }

    uint64_t size() const { return static_cast<uint64_t>(bytes_.size()); }

    void padTo(uint64_t alignment) {
        uint64_t target = alignUp64(size(), alignment);
        bytes_.resize(static_cast<size_t>(target), 0);
    }

    template <typename T>
    void writeTyped(const T* values, size_t count) {
        if (count == 0) return;
        const size_t offset = bytes_.size();
        const size_t add = count * sizeof(T);
        bytes_.resize(offset + add);
        std::memcpy(bytes_.data() + offset, values, add);
    }

    void writeString(std::string_view text) {
        const size_t offset = bytes_.size();
        bytes_.resize(offset + text.size());
        std::memcpy(bytes_.data() + offset, text.data(), text.size());
    }

    std::vector<uint8_t>& bytes() { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
};

} // namespace

uint64_t buildIndexFromDatabase(Database& db, const std::filesystem::path& index_dir,
                                uint64_t generation) {
    if (!db.isOpen()) return 0;
    std::vector<IndexSampleRow> rows = db.exportIndexRows();
    return buildIndexFromRows(rows, index_dir, generation);
}

uint64_t buildIndexFromRows(const std::vector<IndexSampleRow>& rows,
                            const std::filesystem::path& index_dir, uint64_t generation) {
    const uint32_t n = static_cast<uint32_t>(rows.size());

    std::vector<uint32_t> sample_id(n);
    std::vector<uint8_t> sample_type(n);
    std::vector<uint16_t> category_id(n);
    std::vector<uint16_t> bpm_x10(n);
    std::vector<int8_t> key_index(n);
    std::vector<uint8_t> scale_mode(n);
    std::vector<uint8_t> flags(n);
    std::vector<uint32_t> duration_ms(n);
    std::vector<uint32_t> folder_id(n);
    std::vector<uint32_t> peak_index(n);
    std::vector<uint64_t> tag_bitset(n);
    std::vector<uint32_t> name_offset(n);
    std::vector<uint16_t> name_len(n);
    std::vector<uint32_t> path_offset(n);
    std::vector<uint16_t> path_len(n);

    size_t total_strings = 0;
    for (uint32_t i = 0; i < n; ++i) {
        sample_id[i] = rows[i].id;
        sample_type[i] = rows[i].sample_type;
        category_id[i] = rows[i].category_id;
        bpm_x10[i] = rows[i].bpm_x10;
        key_index[i] = rows[i].key_index;
        scale_mode[i] = rows[i].scale_mode;
        flags[i] = rows[i].flags;
        duration_ms[i] = rows[i].duration_ms;
        folder_id[i] = rows[i].folder_id;
        peak_index[i] = rows[i].peak_index;
        tag_bitset[i] = rows[i].tag_bitset;
        name_len[i] = static_cast<uint16_t>(std::min<size_t>(rows[i].name_lower.size(), 65535));
        path_len[i] = static_cast<uint16_t>(std::min<size_t>(rows[i].path.size(), 65535));
        total_strings += name_len[i] + static_cast<size_t>(path_len[i]) * 2;
    }

    ByteWriter writer(sizeof(IndexFileHeader) + static_cast<size_t>(n) * 64 + total_strings + 64);
    writer.writeTyped<IndexFileHeader>(nullptr, 0);
    writer.bytes().resize(sizeof(IndexFileHeader), 0); // placeholder header

    auto place = [&](auto& vec) -> uint64_t {
        writer.padTo(kIndexAlignment);
        uint64_t offset = writer.size();
        writer.writeTyped(vec.data(), vec.size());
        return offset;
    };

    IndexFileHeader header{};
    std::memcpy(header.magic, kIndexMagic, 8);
    header.version = kIndexVersion;
    header.sample_count = n;
    header.generation = generation == 0 ? 1 : generation;

    // Empty sections still need a valid 64-byte aligned offset.
    writer.padTo(kIndexAlignment);
    header.off_sample_id = place(sample_id);
    header.off_sample_type = place(sample_type);
    header.off_category_id = place(category_id);
    header.off_bpm_x10 = place(bpm_x10);
    header.off_key_index = place(key_index);
    header.off_scale_mode = place(scale_mode);
    header.off_flags = place(flags);
    header.off_duration_ms = place(duration_ms);
    header.off_folder_id = place(folder_id);
    header.off_peak_index = place(peak_index);
    header.off_tag_bitset = place(tag_bitset);
    header.off_name_offset = place(name_offset);
    header.off_name_len = place(name_len);
    header.off_path_offset = place(path_offset);
    header.off_path_len = place(path_len);

    writer.padTo(kIndexAlignment);
    header.off_string_arena = writer.size();
    uint64_t cursor = 0;
    for (uint32_t i = 0; i < n; ++i) {
        name_offset[i] = static_cast<uint32_t>(cursor);
        writer.writeString(std::string_view(rows[i].name_lower).substr(0, name_len[i]));
        cursor += name_len[i];
        path_offset[i] = static_cast<uint32_t>(cursor);
        std::string_view path_view(rows[i].path);
        path_view = path_view.substr(0, path_len[i]);
        writer.writeString(path_view);
        cursor += path_len[i];
        // Store a lowercase copy immediately after the real path for fast
        // case-insensitive string-arena search. The header layout is unchanged;
        // path() returns the real path and pathLower() returns the second copy.
        std::string lower_path = toLowerAscii(path_view);
        writer.writeString(lower_path);
        cursor += path_len[i];
    }
    if (writer.size() == header.off_string_arena) writer.writeString(std::string_view("\0", 1));
    writer.padTo(kIndexAlignment);
    header.total_file_size = writer.size();

    // Patch header at start. We need to also patch name/path offsets now that they were
    // filled in (they were originally written before the arena pass).
    uint64_t name_off_section = header.off_name_offset;
    uint64_t path_off_section = header.off_path_offset;
    std::memcpy(writer.bytes().data() + name_off_section, name_offset.data(),
                name_offset.size() * sizeof(uint32_t));
    std::memcpy(writer.bytes().data() + path_off_section, path_offset.data(),
                path_offset.size() * sizeof(uint32_t));
    std::memcpy(writer.bytes().data(), &header, sizeof(header));

    std::error_code ec;
    std::filesystem::create_directories(index_dir, ec);
    std::filesystem::path out_path = index_dir / "index.bin";
    if (writeFileAtomic(out_path, writer.bytes().data(), writer.bytes().size())) {
        // A previous fallback pointer must not shadow this fresh index.bin.
        std::filesystem::remove(index_dir / "index.current", ec);
        return header.generation;
    }
    // Windows may refuse to replace a mapped file. Use a generation file and
    // atomically repoint index.current instead.
    const std::string gen_name = "index_" + std::to_string(header.generation) + ".bin";
    const std::filesystem::path gen_path = index_dir / gen_name;
    if (!writeFileAtomic(gen_path, writer.bytes().data(), writer.bytes().size())) {
        logError("failed to write generation index file atomically");
        return 0;
    }
    if (!writeTextFile(index_dir / "index.current", gen_name)) {
        logError("failed to update index.current");
        return 0;
    }
    return header.generation;
}

} // namespace cratesift
