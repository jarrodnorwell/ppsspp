// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// PPSSPP's text renderer, used for the system dialogs games open. It looks for fonts in the app's bundle
// unless told otherwise, and here they're in the framework's.

#import <Foundation/Foundation.h>

#define PPSSPP_FONT_BUNDLE [NSBundle bundleForClass:NSClassFromString(@"PSPEmulator")]

#include "Common/Render/Text/draw_text_cocoa.mm"
