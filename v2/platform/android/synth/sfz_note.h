// the notes about the sound files an .sfz names and a synth does not play, in the same words for every synth.
// In this folder because the public Sonivox code needs it.
#pragma once
#include <cstdint>
#include <mutex>
#include <string>

namespace midibn {
namespace sfznote {

// `first`: the first such file as UTF-8, shown without its folders. `count`: how many files. `there`: one of them is there and cannot be read, or holds no sound.
inline std::string missing_words(const std::string& first, uint32_t count, bool there)
{
    if (!count) return std::string();
    const uint32_t more = count - 1;
    const std::string name = "\"" + first.substr(first.find_last_of("/\\") + 1) + "\"", why = there ? "could not be read" : more ? "were not found" : "was not found";
    if (!more) return "This SFZ names the sound file " + name + ", which " + why + "; its sounds are silent.";
    return "This SFZ names " + name + " and " + std::to_string(more) + (more == 1 ? " more sound file, which " : " more sound files, which ") + why + "; their sounds are silent.";
}

// Sonivox only: it has no reader for OGG files.
inline std::string ogg_words(uint32_t count)
{
    if (!count) return std::string();
    return std::to_string(count) + " of the sound files this SFZ names " + (count == 1 ? "is an OGG file" : "are OGG files") + ", which the built-in synthesizer cannot read yet; " +
           (count == 1 ? "its" : "their") + " sounds are silent.";
}

// What Sonivox left out of the .sfz loaded last: filled while it loads, read by the window.
class LeftOut {
public:
    void clear() { std::lock_guard<std::mutex> l(lock_); first_.clear(); missing_ = ogg_ = 0; there_ = false; }
    void missing(const std::string& path, bool there) { std::lock_guard<std::mutex> l(lock_); if (missing_++ == 0) first_ = path; if (there) there_ = true; }
    void ogg() { std::lock_guard<std::mutex> l(lock_); ogg_++; }
    // `utf8`: utf8_name.h's function (that header needs windows.h, this one does not).
    std::string words(std::string (*utf8)(const std::string&)) const
    {
        std::lock_guard<std::mutex> l(lock_);
        const std::string a = missing_words(utf8(first_), missing_, there_), b = ogg_words(ogg_);
        return a + (a.empty() || b.empty() ? "" : " ") + b;
    }
private:
    mutable std::mutex lock_;
    std::string first_;
    uint32_t missing_ = 0, ogg_ = 0;
    bool there_ = false;
};

} // namespace sfznote
} // namespace midibn
