// SPDX-License-Identifier: GPL-3.0-or-later
//
// The menu fonts of ReSkate (External/fonts of the submodule, SIL Open Font License), built into the plugin as ReSkate builds them
// into ReSkate.dll (cmake/Runtime.cmake): Montserrat ExtraBold (headings), Montserrat SemiBold (body), Permanent Marker (brushed titles).

#define RS_FONT(name, file)                                                                                                                  \
    __asm__(".section .rodata\n.balign 16\n.global " #name "\n.hidden " #name "\n" #name ":\n.incbin \"" file "\"\n.global " #name           \
            "_end\n.hidden " #name "_end\n" #name "_end:\n.previous\n")

RS_FONT(rs_font_heading, "reference/ReSkate/External/fonts/Montserrat-ExtraBold.ttf");
RS_FONT(rs_font_body, "reference/ReSkate/External/fonts/Montserrat-SemiBold.ttf");
RS_FONT(rs_font_brush, "reference/ReSkate/External/fonts/PermanentMarker-Regular.ttf");
