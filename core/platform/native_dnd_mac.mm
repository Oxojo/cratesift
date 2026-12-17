#include "core/platform/native_dnd.hpp"

#ifdef __APPLE__

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <string>
#include <vector>

namespace cratesift::platform {

namespace {

@interface CratesiftDragSource : NSObject <NSDraggingSource>
@property(nonatomic, assign) BOOL copyOnly;
@end

@implementation CratesiftDragSource
- (NSDragOperation)draggingSession:(NSDraggingSession*)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    (void)session;
    (void)context;
    return self.copyOnly ? NSDragOperationCopy : (NSDragOperationCopy | NSDragOperationLink);
}
@end

} // namespace

bool startFileDrag(void* native_window_handle, const std::vector<std::string>& utf8_paths, bool copy) {
    if (utf8_paths.empty()) return false;
    NSView* view = (__bridge NSView*)native_window_handle;
    if (!view) return false;
    NSWindow* window = view.window;
    NSEvent* event = window ? [NSApp currentEvent] : nil;
    NSMutableArray<NSDraggingItem*>* items = [NSMutableArray arrayWithCapacity:utf8_paths.size()];
    NSPoint mouse = event ? [view convertPoint:event.locationInWindow fromView:nil] : NSMakePoint(10, 10);
    for (const auto& path : utf8_paths) {
        NSString* ns_path = [NSString stringWithUTF8String:path.c_str()];
        if (!ns_path) continue;
        NSURL* url = [NSURL fileURLWithPath:ns_path];
        if (!url) continue;
        NSDraggingItem* item = [[NSDraggingItem alloc] initWithPasteboardWriter:url];
        NSImage* icon = [[NSWorkspace sharedWorkspace] iconForFile:ns_path];
        if (icon) {
            [item setDraggingFrame:NSMakeRect(mouse.x - 16.0, mouse.y - 16.0, 32.0, 32.0) contents:icon];
        }
        [items addObject:item];
    }
    if (items.count == 0) return false;
    CratesiftDragSource* source = [[CratesiftDragSource alloc] init];
    source.copyOnly = copy;
    [view beginDraggingSessionWithItems:items event:event source:source];
    return true;
}

} // namespace cratesift::platform

#endif
