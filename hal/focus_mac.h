/* Take keyboard focus on macOS: a program started from a terminal opens its window behind the terminal's focus,
   so the keys still go to the terminal and the game seems dead. Elsewhere: nothing. */
#ifndef FOCUS_MAC_H
#define FOCUS_MAC_H
#ifdef __APPLE__
#include <objc/objc.h>
#include <objc/message.h>
#include <objc/runtime.h>
static inline void focus_app(void)
{
    id app = ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("NSApplication"), sel_registerName("sharedApplication"));
    ((void (*)(id, SEL, long))objc_msgSend)(app, sel_registerName("setActivationPolicy:"), 0);   /* a normal app: it can take focus */
    id me = ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("NSRunningApplication"), sel_registerName("currentApplication"));
    ((BOOL (*)(id, SEL, unsigned long))objc_msgSend)(me, sel_registerName("activateWithOptions:"), 2);   /* ignoring other apps */
}
#else
static inline void focus_app(void) {}
#endif
#endif
