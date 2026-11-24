// Fonts built into the program (SIL Open Font License, third_party/fonts/OFL.txt):
//   Noto Emoji (monochrome) and Noto Sans Symbols 2, merged after the system UI font so that the icons of the labels
//   (🕘 💾 📂 🖌 ✥ ⟳ ⇄ …) look the same on Windows and Android.
// RS_FONT_DIR is set by the build scripts (absolute path, forward slashes).
#include "fonts.h"
#ifndef RS_FONT_DIR
#error RS_FONT_DIR must be defined by the build
#endif
#if defined(_WIN32)
#define RS_RODATA ".section .rdata,\"dr\"\n"
#else
#define RS_RODATA ".section .rodata\n"
#endif
#define RS_INCBIN(name, file) \
  __asm__(RS_RODATA ".global " #name "\n.balign 16\n" #name ":\n.incbin \"" RS_FONT_DIR "/" file "\"\n.global " #name "_end\n" #name "_end:\n.byte 0\n.text\n"); \
  extern "C" const unsigned char name[]; extern "C" const unsigned char name##_end[];
RS_INCBIN(rs_font_emoji, "NotoEmoji.ttf")
RS_INCBIN(rs_font_symbols2, "NotoSansSymbols2-Regular.ttf")

void addIconFonts(ImGuiIO& io, float size) {
  ImFontConfig c; c.MergeMode = true; c.FontDataOwnedByAtlas = false;
  io.Fonts->AddFontFromMemoryTTF((void*)rs_font_symbols2, (int)(rs_font_symbols2_end - rs_font_symbols2), size, &c);
  io.Fonts->AddFontFromMemoryTTF((void*)rs_font_emoji, (int)(rs_font_emoji_end - rs_font_emoji), size, &c);
}
