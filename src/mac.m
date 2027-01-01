/* mac.m - the parts only AppKit and AudioToolbox can do: the menu bar, popup menus, file dialogs, MIDI. */
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#import <AudioToolbox/AudioToolbox.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "win.h"
static NSString *str(const char *s) { NSString *r = [[NSString alloc] initWithBytes:s length:strlen(s) encoding:NSWindowsCP1252StringEncoding]; return r ? r : @""; }
@interface GameMenu : NSObject <NSMenuDelegate> @end
static GameMenu *g_gm; static uint32_t g_popup_id; static int g_in_popup;
static void fill(NSMenu *n, Menu *m) {
    [n removeAllItems]; n.autoenablesItems = NO;
    for (int i = 0; i < m->n; i++) { MItem *it = &m->it[i]; if (it->flags & 0x800) { [n addItem:NSMenuItem.separatorItem]; continue; }
        char b[256]; int k = 0; const char *tab = NULL; for (const char *s = it->text ? it->text : ""; *s && k < 250; s++) { if (*s == '&') { if (s[1] == '&') b[k++] = *s++; continue; } if (*s == '\t' || *s == '\b') { tab = s + 1; break; } b[k++] = *s; } b[k] = 0;
        NSMenuItem *x = [[NSMenuItem alloc] initWithTitle:str(b) action:it->sub ? nil : @selector(pick:) keyEquivalent:@""]; x.target = g_gm; x.tag = (NSInteger)it->id; x.enabled = !(it->flags & 3); x.state = it->flags & 8 ? NSControlStateValueOn : NSControlStateValueOff;
        if (tab && !strncasecmp(tab, "ctrl+", 5) && strlen(tab) == 6) { char c[2] = { (char)tolower(tab[5]), 0 }; if (!strchr("qhw", c[0])) { x.keyEquivalent = str(c); x.keyEquivalentModifierMask = NSEventModifierFlagCommand; } }
        if (it->sub) { NSMenu *s = [[NSMenu alloc] initWithTitle:str(b)]; s.delegate = g_gm; fill(s, it->sub); x.submenu = s; objc_setAssociatedObject(s, "h", @(it->sub->h), OBJC_ASSOCIATION_RETAIN); } [n addItem:x]; } }
@implementation GameMenu
- (void)pick:(NSMenuItem *)s { if (g_in_popup) g_popup_id = (uint32_t)s.tag; else menu_chosen((uint32_t)s.tag); }
- (void)menuNeedsUpdate:(NSMenu *)n { NSNumber *h = objc_getAssociatedObject(n, "h"); Menu *m = h ? menu_get(h.unsignedIntValue) : NULL; if (!m || g_in_popup) return; static int busy; if (busy) return; busy = 1; menu_about_to_show(m); if (menu_get(h.unsignedIntValue)) fill(n, m); busy = 0; }
- (BOOL)menuHasKeyEquivalent:(NSMenu *)m forEvent:(NSEvent *)e target:(id *)t action:(SEL *)a { return NO; }   /* keys go to the game's own accelerators */
- (void)quit:(id)s { user_close_app(); }
@end
/* for the script's window tests: pick a menu bar item as the user would */
int g_mac_test;
static int pick_in(NSMenu *n, NSInteger id) { if (n.delegate) [n.delegate menuNeedsUpdate:n]; for (NSInteger i = 0; i < n.numberOfItems; i++) { NSMenuItem *x = [n itemAtIndex:i]; if (x.submenu) { if (pick_in(x.submenu, id)) return 1; } else if (x.tag == id && x.action) { fprintf(stderr, "[menu] '%s' enabled %d key '%s'\n", x.title.UTF8String, x.enabled, x.keyEquivalent.UTF8String); [n performActionForItemAtIndex:i]; return 1; } } return 0; }
void mac_pick(uint32_t id) { NSMutableString *b = [NSMutableString new]; for (NSMenuItem *i in NSApp.mainMenu.itemArray) [b appendFormat:@" %@", i.submenu.title]; fprintf(stderr, "[menubar]%s\n", b.UTF8String); if (!pick_in(NSApp.mainMenu, (NSInteger)id)) fprintf(stderr, "[menu] no %u\n", id); }
/* the first start of the app: its copy of the game goes where cities can be saved */
int mac_install(const char *to) { NSFileManager *f = NSFileManager.defaultManager; if ([f fileExistsAtPath:@(to)]) return 1; NSString *from = [NSBundle.mainBundle pathForResource:@"game" ofType:nil], *part = [@(to) stringByAppendingString:@".part"]; if (!from) return 0; NSError *e = nil; [f removeItemAtPath:part error:nil];
    if ([f copyItemAtPath:from toPath:part error:&e] && [f moveItemAtPath:part toPath:@(to) error:&e]) return 1; NSLog(@"cannot copy the game: %@", e); return 0; }
void mac_alert(const char *s) { NSAlert *a = [NSAlert new]; a.messageText = @"SimCity 2000"; a.informativeText = @(s); [a runModal]; }
void mac_beep(void) { if (!g_headless) NSBeep(); }
void mac_init(void) { g_gm = [GameMenu new]; mac_set_menubar(NULL); [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular]; [NSApp activateIgnoringOtherApps:YES]; }
void mac_set_menubar(Menu *m) { if (g_headless) return; NSMenu *bar = [NSMenu new], *app = [[NSMenu alloc] initWithTitle:@"SimCity 2000"]; NSMenuItem *a = [NSMenuItem new]; [app addItemWithTitle:@"Hide SimCity 2000" action:@selector(hide:) keyEquivalent:@"h"]; [app addItem:NSMenuItem.separatorItem]; NSMenuItem *q = [app addItemWithTitle:@"Quit SimCity 2000" action:@selector(quit:) keyEquivalent:@"q"]; q.target = g_gm; a.submenu = app; [bar addItem:a]; if (m) { NSMenu *t = [NSMenu new]; fill(t, m); while (t.numberOfItems) { NSMenuItem *i = [t itemAtIndex:0]; [t removeItemAtIndex:0]; [bar addItem:i]; } } NSApp.mainMenu = bar; }
uint32_t g_menu_answer;
uint32_t mac_popup(Menu *m, int x, int y) { if (g_headless) { if (g_menu_answer) { uint32_t a = g_menu_answer; g_menu_answer = 0; return a; } for (int i = 0; i < m->n; i++) fprintf(stderr, "[popup] %u '%s' %x\n", m->it[i].id, m->it[i].text ? m->it[i].text : "", m->it[i].flags); return 0; } NSWindow *w = NSApp.keyWindow ? NSApp.keyWindow : NSApp.windows.firstObject; NSView *v = w.contentView; NSMenu *n = [NSMenu new]; g_popup_id = 0; g_in_popup = 1; fill(n, m); NSPoint p = NSMakePoint(x, v.isFlipped ? y : v.bounds.size.height - y); if (g_mac_test) { NSTimer *t = [NSTimer timerWithTimeInterval:1 repeats:NO block:^(NSTimer *x) { fprintf(stderr, "[popup] native, %d items, first '%s'\n", (int)n.numberOfItems, n.itemArray.firstObject.title.UTF8String); [n cancelTrackingWithoutAnimation]; [n performActionForItemAtIndex:1]; }]; [NSRunLoop.currentRunLoop addTimer:t forMode:NSEventTrackingRunLoopMode]; }
    [n popUpMenuPositioningItem:nil atLocation:p inView:v]; [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]]; g_in_popup = 0; return g_popup_id; }
int mac_file_dialog(int save, const char *title, const char *dir, const char *name, const char *ext, char *out, int n) { @autoreleasepool { NSSavePanel *p = save ? [NSSavePanel savePanel] : [NSOpenPanel openPanel]; if (*title) p.message = str(title); if (*dir) p.directoryURL = [NSURL fileURLWithPath:@(dir)]; if (save && *name) p.nameFieldStringValue = str(name); if (*ext) { UTType *t = [UTType typeWithFilenameExtension:str(ext).lowercaseString]; if (t) p.allowedContentTypes = @[ t ]; p.allowsOtherFileTypes = YES; } if (!save) ((NSOpenPanel *)p).canChooseDirectories = NO; if (g_mac_test) { int ok = g_mac_test == 2; fprintf(stderr, "[panel] %s '%s' in %s\n", save ? "save" : "open", name, dir); NSTimer *t = [NSTimer timerWithTimeInterval:2 repeats:NO block:^(NSTimer *x) { fprintf(stderr, "[panel] visible %d\n", p.visible); if (ok) [p ok:nil]; else [p cancel:nil]; }]; [NSRunLoop.currentRunLoop addTimer:t forMode:NSModalPanelRunLoopMode]; }
    if ([p runModal] != NSModalResponseOK) return 0; snprintf(out, (size_t)n, "%s", p.URL.path.fileSystemRepresentation); return 1; } }
static MusicPlayer g_mp; static MusicSequence g_ms; static MusicTimeStamp g_len;
int mac_midi_play(const char *path) { mac_midi_stop(); if (NewMusicSequence(&g_ms)) return 0; NSURL *u = [NSURL fileURLWithPath:@(path)]; if (MusicSequenceFileLoad(g_ms, (__bridge CFURLRef)u, kMusicSequenceFile_MIDIType, 0)) { DisposeMusicSequence(g_ms); g_ms = NULL; return 0; } UInt32 c = 0; g_len = 0; MusicSequenceGetTrackCount(g_ms, &c); for (UInt32 i = 0; i < c; i++) { MusicTrack t; MusicTimeStamp l = 0; UInt32 z = sizeof l; MusicSequenceGetIndTrack(g_ms, i, &t); MusicTrackGetProperty(t, kSequenceTrackProperty_TrackLength, &l, &z); if (l > g_len) g_len = l; } NewMusicPlayer(&g_mp); MusicPlayerSetSequence(g_mp, g_ms); MusicPlayerPreroll(g_mp); return MusicPlayerStart(g_mp) == 0; }
void mac_midi_stop(void) { if (g_mp) { MusicPlayerStop(g_mp); DisposeMusicPlayer(g_mp); g_mp = NULL; } if (g_ms) { DisposeMusicSequence(g_ms); g_ms = NULL; } }
void mac_midi_finish(void) { g_len = -2; }
int mac_midi_done(void) { MusicTimeStamp t = 0; if (!g_mp) return 1; MusicPlayerGetTime(g_mp, &t); return t > g_len + 1; }
