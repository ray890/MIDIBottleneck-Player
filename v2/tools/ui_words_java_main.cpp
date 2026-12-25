// midibn-ui-words-java: writes UiWords.java, the Android side of the shared word table (prompt 019, W1).
// Usage: midibn-ui-words-java <output file>      (the checked-in file is
//   v2/android/words/src/main/java/org/midibottleneck/words/UiWords.java)
#include "midibn/app/ui_words_java.h"

#include <cstdio>
#include <fstream>

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: midibn-ui-words-java <output file>\n");
        return 2;
    }
    std::ofstream f(argv[1], std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", argv[1]);
        return 1;
    }
    f << midibn::app::ui_words_java_text();
    return f.good() ? 0 : 1;
}
