// DongApp v2 macOS Native Cocoa Backend
// NSWindow + NSView (CAMetalLayer-backed) + NSTextInputClient IME + NSPasteboard + HiDPI.
// Zero SDL3, zero QuickJS, zero exceptions, zero RTTI.

#include "appcore_internal.h"

#if DONG_APPCORE_HAS_MACOS

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#if __has_feature(objc_arc)
#define DONG_OBJC_RELEASE(x) ((void)0)
#define DONG_BRIDGE_VOID(x) ((__bridge void*)(x))
#else
#define DONG_OBJC_RELEASE(x) [(x) release]
#define DONG_BRIDGE_VOID(x) ((void*)(x))
#endif

namespace {

uint32_t translateMacKeyCode(unsigned short kc) noexcept {
    switch (kc) {
        case kVK_Escape:        return DONG_APP_KEY_ESCAPE;
        case kVK_F1:            return DONG_APP_KEY_F1;
        case kVK_Shift:
        case kVK_RightShift:    return DONG_APP_KEY_SHIFT;
        case kVK_Control:
        case kVK_RightControl:  return DONG_APP_KEY_CTRL;
        case kVK_Home:          return DONG_APP_KEY_HOME;
        case kVK_End:           return DONG_APP_KEY_END;
        case kVK_LeftArrow:     return DONG_APP_KEY_LEFT;
        case kVK_UpArrow:       return DONG_APP_KEY_UP;
        case kVK_RightArrow:    return DONG_APP_KEY_RIGHT;
        case kVK_DownArrow:     return DONG_APP_KEY_DOWN;
        case kVK_Delete:        return DONG_APP_KEY_BACKSPACE;
        case kVK_ForwardDelete: return DONG_APP_KEY_DELETE;
        case kVK_Tab:           return DONG_APP_KEY_TAB;
        case kVK_Return:
        case kVK_ANSI_KeypadEnter: return DONG_APP_KEY_ENTER;
        case kVK_Space:         return DONG_APP_KEY_SPACE;
        case kVK_ANSI_A: return 'a'; case kVK_ANSI_B: return 'b'; case kVK_ANSI_C: return 'c';
        case kVK_ANSI_D: return 'd'; case kVK_ANSI_E: return 'e'; case kVK_ANSI_F: return 'f';
        case kVK_ANSI_G: return 'g'; case kVK_ANSI_H: return 'h'; case kVK_ANSI_I: return 'i';
        case kVK_ANSI_J: return 'j'; case kVK_ANSI_K: return 'k'; case kVK_ANSI_L: return 'l';
        case kVK_ANSI_M: return 'm'; case kVK_ANSI_N: return 'n'; case kVK_ANSI_O: return 'o';
        case kVK_ANSI_P: return 'p'; case kVK_ANSI_Q: return 'q'; case kVK_ANSI_R: return 'r';
        case kVK_ANSI_S: return 's'; case kVK_ANSI_T: return 't'; case kVK_ANSI_U: return 'u';
        case kVK_ANSI_V: return 'v'; case kVK_ANSI_W: return 'w'; case kVK_ANSI_X: return 'x';
        case kVK_ANSI_Y: return 'y'; case kVK_ANSI_Z: return 'z';
        case kVK_ANSI_0: return '0'; case kVK_ANSI_1: return '1'; case kVK_ANSI_2: return '2';
        case kVK_ANSI_3: return '3'; case kVK_ANSI_4: return '4'; case kVK_ANSI_5: return '5';
        case kVK_ANSI_6: return '6'; case kVK_ANSI_7: return '7'; case kVK_ANSI_8: return '8';
        case kVK_ANSI_9: return '9';
        case kVK_ANSI_Minus: return '-';
        case kVK_ANSI_Equal: return '=';
        case kVK_ANSI_LeftBracket: return '[';
        case kVK_ANSI_RightBracket: return ']';
        case kVK_ANSI_Backslash: return '\\';
        case kVK_ANSI_Semicolon: return ';';
        case kVK_ANSI_Grave: return '`';
        case kVK_ANSI_Comma: return ',';
        case kVK_ANSI_Slash: return '/';
        default: return static_cast<uint32_t>(kc);
    }
}

int32_t utf16IndexToCodepointIndex(NSString* str, NSUInteger utf16_idx) noexcept {
    if (!str || utf16_idx == 0u) return 0;
    const NSUInteger len = [str length];
    const NSUInteger clamped = std::min(utf16_idx, len);
    int32_t cps = 0;
    for (NSUInteger i = 0u; i < clamped; ++i) {
        const unichar c = [str characterAtIndex:i];
        if (c >= 0xDC00u && c <= 0xDFFFu && i > 0u) {
            const unichar prev = [str characterAtIndex:i - 1u];
            if (prev >= 0xD800u && prev <= 0xDBFFu) continue;
        }
        ++cps;
    }
    return cps;
}

char* macosClipboardGetText(DongClipboard* /*cb*/) {
    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        NSString* str = [pb stringForType:NSPasteboardTypeString];
        if (!str) return nullptr;
        const char* utf8 = [str UTF8String];
        if (!utf8) return nullptr;
        const size_t len = std::strlen(utf8);
        char* out = static_cast<char*>(std::malloc(len + 1u));
        if (out) {
            std::memcpy(out, utf8, len + 1u);
        }
        return out;
    }
}

int macosClipboardSetText(DongClipboard* /*cb*/, const char* text) {
    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        NSString* ns = [NSString stringWithUTF8String:(text ? text : "")];
        if (!ns) return 0;
        return [pb setString:ns forType:NSPasteboardTypeString] ? 1 : 0;
    }
}

int macosClipboardHasText(DongClipboard* /*cb*/) {
    @autoreleasepool {
        NSPasteboard* pb = [NSPasteboard generalPasteboard];
        NSString* str = [pb stringForType:NSPasteboardTypeString];
        return (str && [str length] > 0u) ? 1 : 0;
    }
}

} // namespace

namespace dong::appcore_v2 {

struct MacOsWindowState {
    dong_app_t* app = nullptr;
    MacOsCallbacks cbs{};
    NSWindow* window = nil;
    NSView* view = nil;
    id window_delegate = nil;
    NSMutableString* marked_text = nil;
    NSRange marked_selected_range = {NSNotFound, 0u};
    bool shift_down = false;
    bool ctrl_down = false;
    bool fullscreen = false;
};

} // namespace dong::appcore_v2

@interface DongCocoaView : NSView <NSTextInputClient> {
@public
    dong::appcore_v2::MacOsWindowState* _state;
}
- (instancetype)initWithFrame:(NSRect)frame state:(dong::appcore_v2::MacOsWindowState*)state;
- (void)syncMetalDrawableSize;
- (void)clearMarkedTextInternal;
@end

@implementation DongCocoaView

- (instancetype)initWithFrame:(NSRect)frame state:(dong::appcore_v2::MacOsWindowState*)state {
    self = [super initWithFrame:frame];
    if (self) {
        _state = state;
        [self setLayer:[self makeBackingLayer]];
        [self setWantsLayer:YES];
        [self syncMetalDrawableSize];
    }
    return self;
}

- (CALayer*)makeBackingLayer {
    CAMetalLayer* layer = [CAMetalLayer layer];
    layer.contentsScale = self.window ? self.window.backingScaleFactor : [NSScreen mainScreen].backingScaleFactor;
    return layer;
}

- (BOOL)wantsUpdateLayer {
    return YES;
}

- (BOOL)isFlipped {
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (void)syncMetalDrawableSize {
    if (![self.layer isKindOfClass:[CAMetalLayer class]]) return;
    CAMetalLayer* metal_layer = (CAMetalLayer*)self.layer;
    const CGFloat scale = self.window ? self.window.backingScaleFactor : [NSScreen mainScreen].backingScaleFactor;
    metal_layer.contentsScale = scale;
    const NSSize bounds = self.bounds.size;
    metal_layer.drawableSize = CGSizeMake(
        std::max<CGFloat>(1.0, std::round(bounds.width * scale)),
        std::max<CGFloat>(1.0, std::round(bounds.height * scale)));
}

- (void)clearMarkedTextInternal {
    if (!_state || !_state->marked_text) return;
    [_state->marked_text setString:@""];
    _state->marked_selected_range = NSMakeRange(0u, 0u);
    if (_state->cbs.dispatch_event) {
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_TEXT_EDITING;
        ev.text_editing.text = "";
        ev.text_editing.cursor = 0;
        ev.text_editing.selection_length = 0;
        _state->cbs.dispatch_event(_state->app, ev);
    }
}

- (void)emitMouseMove:(NSEvent*)event {
    if (!_state || !_state->cbs.dispatch_event) return;
    const NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_MOUSE_MOVE;
    ev.mouse_move.x = static_cast<int32_t>(std::lround(pt.x));
    ev.mouse_move.y = static_cast<int32_t>(std::lround(pt.y));
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)emitMouseButton:(NSEvent*)event button:(int32_t)btn pressed:(int)pressed {
    if (!_state || !_state->cbs.dispatch_event) return;
    const NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_MOUSE_BUTTON;
    ev.mouse_button.button = btn;
    ev.mouse_button.pressed = pressed;
    ev.mouse_button.x = static_cast<int32_t>(std::lround(pt.x));
    ev.mouse_button.y = static_cast<int32_t>(std::lround(pt.y));
    // macosDispatchEventCb updates app->held_mouse_mask so windowDidResignKey releases drags.
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)mouseMoved:(NSEvent*)event          { [self emitMouseMove:event]; }
- (void)mouseDragged:(NSEvent*)event        { [self emitMouseMove:event]; }
- (void)rightMouseDragged:(NSEvent*)event   { [self emitMouseMove:event]; }
- (void)otherMouseDragged:(NSEvent*)event   { [self emitMouseMove:event]; }
- (void)mouseDown:(NSEvent*)event           { [self emitMouseButton:event button:1 pressed:1]; }
- (void)mouseUp:(NSEvent*)event             { [self emitMouseButton:event button:1 pressed:0]; }
- (void)rightMouseDown:(NSEvent*)event      { [self emitMouseButton:event button:3 pressed:1]; }
- (void)rightMouseUp:(NSEvent*)event        { [self emitMouseButton:event button:3 pressed:0]; }
- (void)otherMouseDown:(NSEvent*)event      { [self emitMouseButton:event button:2 pressed:1]; }
- (void)otherMouseUp:(NSEvent*)event        { [self emitMouseButton:event button:2 pressed:0]; }

- (void)scrollWheel:(NSEvent*)event {
    if (!_state || !_state->cbs.dispatch_event) return;
    const NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    float dx = static_cast<float>([event scrollingDeltaX]);
    float dy = static_cast<float>([event scrollingDeltaY]);
    if ([event hasPreciseScrollingDeltas]) {
        dx /= dong::appcore_v2::kWheelPxPerNotch;
        dy /= dong::appcore_v2::kWheelPxPerNotch;
    }
    // AppKit positive scrollingDeltaY scrolls up; Dong convention: positive delta_y scrolls down.
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_MOUSE_WHEEL;
    ev.mouse_wheel.x = static_cast<int32_t>(std::lround(pt.x));
    ev.mouse_wheel.y = static_cast<int32_t>(std::lround(pt.y));
    ev.mouse_wheel.delta_x = -dx;
    ev.mouse_wheel.delta_y = -dy;
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)keyDown:(NSEvent*)event {
    if (!_state || !_state->cbs.dispatch_event) return;
    const uint32_t kc = translateMacKeyCode([event keyCode]);
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_KEY;
    ev.key.key_code = kc;
    ev.key.scancode = static_cast<uint32_t>([event keyCode]);
    ev.key.pressed = 1;
    ev.key.repeat = [event isARepeat] ? 1 : 0;
    if (_state->cbs.track_key) _state->cbs.track_key(_state->app, kc, true);
    _state->cbs.dispatch_event(_state->app, ev);
    if (_state->cbs.is_text_input_enabled && _state->cbs.is_text_input_enabled(_state->app)) {
        [self interpretKeyEvents:@[event]];
    }
}

- (void)keyUp:(NSEvent*)event {
    if (!_state || !_state->cbs.dispatch_event) return;
    const uint32_t kc = translateMacKeyCode([event keyCode]);
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_KEY;
    ev.key.key_code = kc;
    ev.key.scancode = static_cast<uint32_t>([event keyCode]);
    ev.key.pressed = 0;
    ev.key.repeat = 0;
    if (_state->cbs.track_key) _state->cbs.track_key(_state->app, kc, false);
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)flagsChanged:(NSEvent*)event {
    if (!_state || !_state->cbs.dispatch_event) return;
    const NSEventModifierFlags flags = [event modifierFlags];
    const bool shift = (flags & NSEventModifierFlagShift) != 0;
    const bool ctrl = (flags & NSEventModifierFlagControl) != 0;
    if (shift != _state->shift_down) {
        _state->shift_down = shift;
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_KEY;
        ev.key.key_code = DONG_APP_KEY_SHIFT;
        ev.key.pressed = shift ? 1 : 0;
        if (_state->cbs.track_key) _state->cbs.track_key(_state->app, DONG_APP_KEY_SHIFT, shift);
        _state->cbs.dispatch_event(_state->app, ev);
    }
    if (ctrl != _state->ctrl_down) {
        _state->ctrl_down = ctrl;
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_KEY;
        ev.key.key_code = DONG_APP_KEY_CTRL;
        ev.key.pressed = ctrl ? 1 : 0;
        if (_state->cbs.track_key) _state->cbs.track_key(_state->app, DONG_APP_KEY_CTRL, ctrl);
        _state->cbs.dispatch_event(_state->app, ev);
    }
}

// --- NSTextInputClient ---

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    if (!_state || !_state->cbs.dispatch_event) return;
    NSString* ns = [string isKindOfClass:[NSAttributedString class]]
                       ? [(NSAttributedString*)string string]
                       : (NSString*)string;
    [self clearMarkedTextInternal];
    if (!ns || [ns length] == 0u) return;
    const char* utf8 = [ns UTF8String];
    if (!utf8 || !utf8[0]) return;
    const unsigned char c0 = static_cast<unsigned char>(utf8[0]);
    if (c0 < 0x20u || c0 == 0x7Fu) return;
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_TEXT;
    ev.text.text = utf8;
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    if (!_state || !_state->cbs.dispatch_event) return;
    NSString* ns = [string isKindOfClass:[NSAttributedString class]]
                       ? [(NSAttributedString*)string string]
                       : (NSString*)string;
    if (!ns || [ns length] == 0u) {
        [self clearMarkedTextInternal];
        return;
    }
    [_state->marked_text setString:ns];
    _state->marked_selected_range = selectedRange;
    const char* utf8 = [_state->marked_text UTF8String];
    const int32_t cur_cp = utf16IndexToCodepointIndex(_state->marked_text, selectedRange.location);
    const int32_t end_cp = utf16IndexToCodepointIndex(_state->marked_text, selectedRange.location + selectedRange.length);
    dong_app_event_t ev{};
    ev.type = DONG_APP_EVENT_TEXT_EDITING;
    ev.text_editing.text = utf8 ? utf8 : "";
    ev.text_editing.cursor = cur_cp;
    ev.text_editing.selection_length = std::max<int32_t>(0, end_cp - cur_cp);
    _state->cbs.dispatch_event(_state->app, ev);
}

- (void)unmarkText {
    [self clearMarkedTextInternal];
}

- (NSRange)selectedRange {
    return NSMakeRange(NSNotFound, 0u);
}

- (NSRange)markedRange {
    if (_state && _state->marked_text && [_state->marked_text length] > 0u) {
        return NSMakeRange(0u, [_state->marked_text length]);
    }
    return NSMakeRange(NSNotFound, 0u);
}

- (BOOL)hasMarkedText {
    return _state && _state->marked_text && [_state->marked_text length] > 0u;
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
    (void)range;
    if (actualRange) *actualRange = NSMakeRange(NSNotFound, 0u);
    return nil;
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText {
    return @[];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
    (void)range;
    if (actualRange) *actualRange = NSMakeRange(0u, 0u);
    if (!_state || !self.window) return NSZeroRect;
    float cx = 0.0f, cy = 0.0f, cw = 2.0f, ch = 16.0f;
    (void)dong::appcore_v2::queryImeCaretRect(_state->app, &cx, &cy, &cw, &ch);
    const NSRect view_rect = NSMakeRect(cx, cy, std::max(1.0f, cw), std::max(12.0f, ch));
    const NSRect win_rect = [self convertRect:view_rect toView:nil];
    return [self.window convertRectToScreen:win_rect];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return 0u;
}

- (void)doCommandBySelector:(SEL)selector {
    (void)selector;
}

@end

@interface DongCocoaWindowDelegate : NSObject <NSWindowDelegate> {
@public
    dong::appcore_v2::MacOsWindowState* _state;
}
- (instancetype)initWithState:(dong::appcore_v2::MacOsWindowState*)state;
@end

@implementation DongCocoaWindowDelegate

- (instancetype)initWithState:(dong::appcore_v2::MacOsWindowState*)state {
    self = [super init];
    if (self) {
        _state = state;
    }
    return self;
}

- (void)notifyMetrics {
    if (!_state || !_state->window || !_state->view) return;
    DongCocoaView* dv = (DongCocoaView*)_state->view;
    [dv syncMetalDrawableSize];
    const CGFloat scale = _state->window.backingScaleFactor;
    const NSSize logical = _state->view.bounds.size;
    const uint32_t lw = static_cast<uint32_t>(std::max<long>(1L, std::lround(logical.width)));
    const uint32_t lh = static_cast<uint32_t>(std::max<long>(1L, std::lround(logical.height)));
    const uint32_t pw = dong::appcore_v2::toPhysicalDim(lw, static_cast<float>(scale));
    const uint32_t ph = dong::appcore_v2::toPhysicalDim(lh, static_cast<float>(scale));
    if (_state->cbs.on_dpi_changed) {
        _state->cbs.on_dpi_changed(_state->app, static_cast<float>(scale), pw, ph, lw, lh);
    }
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (_state && _state->cbs.dispatch_event) {
        dong_app_event_t ev{};
        ev.type = DONG_APP_EVENT_QUIT;
        _state->cbs.dispatch_event(_state->app, ev);
    }
    return NO;
}

- (void)windowDidResize:(NSNotification*)notification {
    (void)notification;
    [self notifyMetrics];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    (void)notification;
    [self notifyMetrics];
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (!_state) return;
    [(DongCocoaView*)_state->view clearMarkedTextInternal];
    if (_state->cbs.release_inputs) {
        _state->cbs.release_inputs(_state->app);
    }
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification {
    (void)notification;
    if (_state) {
        _state->fullscreen = true;
        if (_state->cbs.on_fullscreen_changed) _state->cbs.on_fullscreen_changed(_state->app, true);
    }
}

- (void)windowDidExitFullScreen:(NSNotification*)notification {
    (void)notification;
    if (_state) {
        _state->fullscreen = false;
        if (_state->cbs.on_fullscreen_changed) _state->cbs.on_fullscreen_changed(_state->app, false);
    }
}

@end

namespace dong::appcore_v2 {

MacOsWindowState* macosCreateWindow(dong_app_t* app,
                                    const char* title,
                                    uint32_t logical_w,
                                    uint32_t logical_h,
                                    bool resizable,
                                    bool fullscreen,
                                    const MacOsCallbacks& cbs,
                                    float* out_dpi_scale,
                                    uint32_t* out_phys_w,
                                    uint32_t* out_phys_h) {
    @autoreleasepool {
        NSApplication* nsapp = [NSApplication sharedApplication];
        [nsapp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [nsapp finishLaunching];

        auto* state = new MacOsWindowState();
        state->app = app;
        state->cbs = cbs;
        state->marked_text = [[NSMutableString alloc] init];

        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        if (resizable) style |= NSWindowStyleMaskResizable;

        const NSRect frame = NSMakeRect(0.0, 0.0, static_cast<CGFloat>(logical_w), static_cast<CGFloat>(logical_h));
        NSWindow* win = [[NSWindow alloc] initWithContentRect:frame
                                                    styleMask:style
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        if (!win) {
            DONG_OBJC_RELEASE(state->marked_text);
            delete state;
            return nullptr;
        }
        DongCocoaView* view = [[DongCocoaView alloc] initWithFrame:frame state:state];
        DongCocoaWindowDelegate* del = [[DongCocoaWindowDelegate alloc] initWithState:state];
        [win setContentView:view];
        [win setDelegate:del];
        [win setAcceptsMouseMovedEvents:YES];
        [win setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        NSString* nstitle = [NSString stringWithUTF8String:(title && title[0] ? title : "Dong Application")];
        if (nstitle) [win setTitle:nstitle];
        [win center];
        [win makeFirstResponder:view];
        [win makeKeyAndOrderFront:nil];
        [nsapp activateIgnoringOtherApps:YES];

        state->window = win;
        state->view = view;
        state->window_delegate = del;
        [view syncMetalDrawableSize];

        if (fullscreen) {
            [win toggleFullScreen:nil];
        }

        const float scale = clampDpiScale(static_cast<float>([win backingScaleFactor]));
        if (out_dpi_scale) *out_dpi_scale = scale;
        if (out_phys_w) *out_phys_w = toPhysicalDim(logical_w, scale);
        if (out_phys_h) *out_phys_h = toPhysicalDim(logical_h, scale);
        return state;
    }
}

void macosDestroyWindow(MacOsWindowState* state) {
    if (!state) return;
    @autoreleasepool {
        if (state->window) {
            [state->window setDelegate:nil];
            [state->window close];
            DONG_OBJC_RELEASE(state->window);
            state->window = nil;
        }
        if (state->view) {
            DONG_OBJC_RELEASE(state->view);
            state->view = nil;
        }
        if (state->window_delegate) {
            DONG_OBJC_RELEASE(state->window_delegate);
            state->window_delegate = nil;
        }
        if (state->marked_text) {
            DONG_OBJC_RELEASE(state->marked_text);
            state->marked_text = nil;
        }
    }
    delete state;
}

void macosPollEvents(MacOsWindowState* state, bool allow_idle_wait, uint32_t idle_wait_ms) {
    if (!state) return;
    @autoreleasepool {
        NSApplication* nsapp = [NSApplication sharedApplication];
        NSDate* until = allow_idle_wait
                            ? [NSDate dateWithTimeIntervalSinceNow:static_cast<NSTimeInterval>(idle_wait_ms) * 0.001]
                            : [NSDate distantPast];
        bool first = true;
        for (;;) {
            NSEvent* ev = [nsapp nextEventMatchingMask:NSEventMaskAny
                                             untilDate:(first ? until : [NSDate distantPast])
                                                inMode:NSDefaultRunLoopMode
                                               dequeue:YES];
            first = false;
            if (!ev) break;
            [nsapp sendEvent:ev];
        }
        [nsapp updateWindows];
    }
}

void* macosGetNativeWindow(MacOsWindowState* state) {
    return (state && state->window) ? DONG_BRIDGE_VOID(state->window) : nullptr;
}

void* macosGetMetalLayer(MacOsWindowState* state) {
    return (state && state->view && state->view.layer) ? DONG_BRIDGE_VOID(state->view.layer) : nullptr;
}

float macosGetDpiScale(MacOsWindowState* state) {
    if (!state || !state->window) return 1.0f;
    return clampDpiScale(static_cast<float>([state->window backingScaleFactor]));
}

void macosSetFullscreen(MacOsWindowState* state, bool fullscreen) {
    if (!state || !state->window) return;
    @autoreleasepool {
        const bool cur = ([state->window styleMask] & NSWindowStyleMaskFullScreen) != 0;
        if (cur != fullscreen) {
            [state->window toggleFullScreen:nil];
        }
    }
}

bool macosIsFullscreen(MacOsWindowState* state) {
    if (!state || !state->window) return false;
    return state->fullscreen;
}

void macosSetTitle(MacOsWindowState* state, const char* title) {
    if (!state || !state->window || !title) return;
    @autoreleasepool {
        NSString* ns = [NSString stringWithUTF8String:title];
        if (ns) [state->window setTitle:ns];
    }
}

void macosClearMarkedText(MacOsWindowState* state) {
    if (!state || !state->view) return;
    @autoreleasepool {
        [(DongCocoaView*)state->view clearMarkedTextInternal];
    }
}

DongClipboard* macosDefaultClipboard() noexcept {
    static const DongClipboardVTable kVtable = {
        &macosClipboardGetText,
        &macosClipboardSetText,
        &macosClipboardHasText,
    };
    static DongClipboard s_cb = {&kVtable, nullptr};
    return &s_cb;
}

} // namespace dong::appcore_v2

#endif // DONG_APPCORE_HAS_MACOS
