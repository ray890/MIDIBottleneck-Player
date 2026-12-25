// The rule that changes a channel's notes (velocity, key shift). Part of channels_app_tests.cpp, whose rig it uses.
namespace {
typedef engine::ChannelNoteRule NoteRule;
NoteRule make_notes(int key, int percent = 100, int shift = 0, int low = engine::ChannelRule::kNoLow, int high = engine::ChannelRule::kNoHigh)
{
    NoteRule r;
    r.key_shift = static_cast<int16_t>(key);
    r.velocity.percent = static_cast<int16_t>(percent); r.velocity.shift = static_cast<int16_t>(shift);
    r.velocity.low = static_cast<int16_t>(low); r.velocity.high = static_cast<int16_t>(high);
    return r;
}
std::string words(const std::vector<uint32_t>& v)
{
    std::string s;
    for (uint32_t p : v) s += std::to_string(p & 0xFF) + "." + std::to_string((p >> 8) & 0xFF) + "." + std::to_string(p >> 16) + " ";
    return s;
}
std::vector<uint32_t> notes_of(RuleRig& rig)   // the notes and key pressures that reached the output
{
    std::vector<uint32_t> v;
    for (uint32_t p : rig.output->all()) if ((p & 0xF0) < 0xB0) v.push_back(p);
    return v;
}
// What a strict synth holds at the end: empty when every note was released and no release came for a silent key.
std::string held(const std::vector<uint32_t>& sent)
{
    std::map<uint32_t, int> keys;
    for (uint32_t p : sent) {
        if ((p & 0xF0) == 0xA0) continue;
        if ((p & 0xF0) == 0x90 && (p >> 16) != 0) ++keys[p & 0x7F0F];
        else if (--keys[p & 0x7F0F] < 0) return "a release for a silent key " + words({ p });
    }
    for (const auto& k : keys) if (k.second != 0) return "still held " + words({ k.first });
    return std::string();
}
void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
} // namespace

void test_note_rules()
{
    const char* s = "notes";
    typedef engine::ChannelOverrideState State;
    const int none = engine::ChannelRule::kNoLow;
    {   // velocity
        State st;
        bool kept = false;   // whether the message changed the notes the rules keep
        auto sent = [&](const NoteRule& r, int status, int v) { st.set_note_rule(0, r, false); return static_cast<int>(st.change_note(word(status, 60, v), kept) >> 16); };
        const NoteRule r = make_notes(0, 50, -10, 20, 100);
        check(s, sent(r, 0x90, 100) == 40 && sent(r, 0x90, 1) == 20, "scale, shift, keep at least");
        check(s, sent(r, 0x90, 0) == 0 && sent(r, 0x80, 77) == 77 && sent(r, 0xA0, 77) == 77 && sent(r, 0x91, 77) == 77, "releases, key pressure and other channels stay");
        check(s, sent(make_notes(0, 0), 0x90, 100) == 1 && sent(make_notes(0, 200, 50), 0x90, 100) == 127, "1 to 127");
        check(s, sent(make_notes(0, 100, 0, none, 90), 0x90, 100) == 90, "keep at most");
        st.set_note_rule(0, make_notes(7), false);
        check(s, !kept, "velocity alone keeps no note");
        st.change_note(word(0x90, 60, 9), kept);
        check(s, kept, "a moved note is kept");
        st.set_note_rule(0, NoteRule(), true);
        check(s, st.any_rules() && st.change_note(word(0x80, 60, 5), kept) == word(0x80, 67, 5) && kept, "off: a moved note is released where it sounds");
        st.settle_notes();
        check(s, !st.any_rules() && !st.any_changes(), "then nothing is looked at");
        for (const NoteRule& bad : { make_notes(49), make_notes(0, 201), make_notes(0, 100, 0, 90, 40) }) {
            bool refused = false;
            try { st.set_note_rule(0, bad, false); } catch (const models::ModelException&) { refused = true; }
            check(s, refused, "an impossible rule is refused");
        }
    }
    for (int form = 0; form < 3; ++form) for (int ordered = 0; ordered < 2; ++ordered) for (int monitor = 0; monitor < 2; ++monitor) {
        const std::string name = "form " + std::to_string(form) + (ordered ? " ordered" : " classic") + (monitor ? " monitored: " : ": ");
        auto prepare = [&](RuleRig& rig) {
            rig.engine.set_preserve_playback_queue_on_pause_seek(ordered != 0);
            rig.engine.set_channel_monitoring(monitor != 0);
        };
        {   // the rule changed on the engine's thread at exact places
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            rig.rule(7, ChannelAttribute::Volume, 50, 0);   // messages go one by one, so each change has its exact place
            size_t notes = 0;
            rig.output->after = [&](size_t n) {
                if ((rig.output->all()[n - 1] & 0xF0) >= 0xB0) return;
                ++notes;
                if (notes == 1) rig.engine.set_channel_note_rule(0, make_notes(2));
                if (notes == 3) rig.engine.set_channel_note_rule(0, make_notes(5, 50));
                if (notes == 6) rig.engine.set_channel_note_rule(0, NoteRule());
                if (notes == 12) rig.engine.set_channel_note_rule(0, make_notes(48));
            };
            rig.start(rule_song({ { 0, { 0x90, 60, 100 } }, { 0, { 0x90, 60, 100 } }, { 0, { 0x90, 64, 100 } }, { 0, { 0xA0, 64, 9 } },
                { 0, { 0x80, 64, 33 } }, { 1, { 0x90, 64, 100 } }, { 1, { 0x90, 60, 0 } }, { 1, { 0x90, 72, 80 } }, { 1, { 0x80, 60, 0 } },
                { 1, { 0x80, 72, 0 } }, { 1, { 0x80, 64, 0 } }, { 2, { 0x90, 64, 3 } }, { 2, { 0x90, 79, 3 } }, { 2, { 0x90, 80, 3 } },
                { 2, { 0xA0, 80, 3 } }, { 2, { 0x80, 80, 3 } }, { 2, { 0x80, 79, 3 } }, { 3, { 0x80, 64, 0 } }, { 3, { 0x99, 36, 90 } }, { 3, { 0x89, 36, 0 } } }));
            rig.finish();
            eq(s, name + "each release goes where its start went", words({ word(0x90, 60, 100), word(0x90, 62, 100), word(0x90, 66, 100),
                word(0xA0, 66, 9), word(0x80, 66, 33), word(0x90, 69, 50), word(0x90, 62, 0), word(0x90, 72, 80), word(0x80, 60, 0),
                word(0x80, 72, 0), word(0x80, 69, 0), word(0x90, 64, 3), word(0x90, 127, 3), word(0x80, 127, 3), word(0x80, 64, 0),
                word(0x99, 36, 90), word(0x89, 36, 0) }), words(notes_of(rig)));
            if (monitor) {
                const engine::MidiChannelSnapshot c = rig.engine.channel_snapshot()->channels[0];
                eq(s, name + "left out, changed, sent, keys down", "3 9 15 0", num(c.left_out_events) + " " + num(c.rewritten_events) + " " + num(c.sent_events) + " " + num(c.keys_down));
            }
        }
        if (monitor) {   // the page shows the values that were sent, not the song's
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            rig.rule(0, ChannelAttribute::Volume, 50, 0);
            rig.rule(0, ChannelAttribute::Aftertouch, 50, 1);
            rig.start(rule_song({ { 0, { 0x90, 60, 9 } }, { 0, { 0xB0, 7, 100 } }, { 0, { 0xD0, 80 } }, { 0, { 0x80, 60, 0 } } }));
            rig.finish();
            const engine::MidiChannelSnapshot c = rig.engine.channel_snapshot()->channels[0];
            eq(s, name + "volume and aftertouch as sent", "50 41", num(c.volume) + " " + num(c.channel_pressure));
        }
        {   // down past key 0, on the drum channel with its own rule
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            rig.engine.set_channel_note_rule(9, make_notes(-48));
            rig.start(rule_song({ { 0, { 0x99, 47, 90 } }, { 0, { 0x99, 48, 90 } }, { 1, { 0x89, 47, 0 } }, { 1, { 0x99, 48, 0 } }, { 1, { 0x90, 40, 9 } }, { 1, { 0x80, 40, 0 } } }));
            rig.finish();
            eq(s, name + "key 0 is the last one", words({ word(0x99, 0, 90), word(0x99, 0, 0), word(0x90, 40, 9), word(0x80, 40, 0) }), words(notes_of(rig)));
        }
        {   // many overlapping notes, the rule changed over and over, first switched on inside the song
            std::vector<RuleEvent> e;
            std::vector<std::pair<int, int>> down;
            uint32_t seed = 12345;
            auto next = [&](size_t n) { seed = seed * 1103515245u + 12345u; return static_cast<int>((seed >> 16) % n); };
            for (uint32_t i = 0; i < 1500 || !down.empty(); ++i) {
                const bool start = i < 1500 && (down.empty() || next(5) < 3);
                if (start) { const int c = next(3); down.push_back({ c, next(4) == 0 ? next(128) : 60 + next(4) }); }
                const size_t at = start ? down.size() - 1 : static_cast<size_t>(next(down.size()));
                const bool zero = start || next(2) != 0;
                e.push_back({ i / 100, { static_cast<uint8_t>((zero ? 0x90 : 0x80) | down[at].first), static_cast<uint8_t>(down[at].second),
                    static_cast<uint8_t>(start ? 1 + next(127) : zero ? 0 : 64) } });
                if (!start) down.erase(down.begin() + static_cast<std::ptrdiff_t>(at));
            }
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            static const int shifts[] = { 0, 2, -3, 0, 48, 1, -48, 0, 12, 30 };
            rig.output->after = [&](size_t n) {
                if (n % 41 != 0) return;
                rig.engine.set_channel_note_rule(0, make_notes(shifts[n / 41 % 10], n % 2 ? 50 : 100));
                rig.engine.set_channel_note_rule(1, make_notes(shifts[(n / 41 + 3) % 10]));
            };
            rig.start(rule_song(e));
            rig.finish();
            check(s, notes_of(rig).size() > 1200, name + "the notes were sent");
            eq(s, name + "no note hangs", "", held(notes_of(rig)));
        }
        for (int off = 0; off < 2; ++off) {   // a Seek, or the channel off and on: a release left over is the new rule's
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            rig.engine.set_channel_note_rule(0, make_notes(2));
            rig.start(rule_song({ { 0, { 0x90, 60, 100 } }, { 700, { 0x80, 60, 1 } }, { 710, { 0x90, 60, 100 } }, { 720, { 0x80, 60, 2 } } }));
            for (int i = 0; i < 2000 && rig.count(word(0x90, 62, 100)) == 0; ++i) nap(1);
            if (off) { rig.engine.set_channel_enabled(0, false); nap(80); rig.engine.set_channel_enabled(0, true); }
            else check(s, rig.engine.seek(500000).ok(), name + "seek");
            nap(80);
            rig.engine.set_channel_note_rule(0, make_notes(5));
            rig.finish();
            eq(s, name + (off ? "after switching the channel off and on" : "after a seek"),
                words({ word(0x90, 62, 100), word(0x80, 65, 1), word(0x90, 65, 100), word(0x80, 65, 2) }), words(notes_of(rig)));
        }
        {   // Wait mode: Pause hands a waiting release back; the rule changes; it still goes where its note was started
            RuleRig rig(static_cast<RuleOutput::Form>(form));
            prepare(rig);
            rig.engine.set_channel_note_rule(0, make_notes(2));
            rig.output->block = word(0x80, 62, 7);
            rig.start(rule_song({ { 0, { 0xB5, 121, 0 } }, { 0, { 0x90, 60, 100 } }, { 1, { 0x80, 60, 7 } }, { 300, { 0x90, 60, 100 } }, { 310, { 0x80, 60, 8 } } }));
            for (int i = 0; i < 3000 && !rig.output->entered; ++i) nap(1);
            check(s, rig.output->entered && rig.engine.pause().ok(), name + "pause while the release waits");
            rig.engine.set_channel_note_rule(0, make_notes(5));
            rig.engine.resume();
            rig.finish();
            eq(s, name + "a release that was handed back", words({ word(0x90, 62, 100), word(0x80, 62, 7), word(0x90, 65, 100), word(0x80, 65, 8) }), words(notes_of(rig)));
        }
        {   // a rule elsewhere, or switched off again, sends the song as it is
            std::string first;
            for (int which = 0; which < 3; ++which) {
                RuleRig rig(static_cast<RuleOutput::Form>(form));
                prepare(rig);
                if (which != 0) rig.engine.set_channel_note_rule(which == 1 ? 5 : 0, make_notes(12, 50));
                if (which == 2) rig.engine.set_channel_note_rule(0, NoteRule());
                rig.start(rule_song(busy_events()));
                rig.finish();
                if (which == 0) first = words(rig.output->all());
                else eq(s, name + "the song as it is", first, words(rig.output->all()));
            }
            check(s, first.size() > 5000, name + "the song was sent");
        }
    }
    eq(s, "in words", "transpose +2 \xC2\xB7 velocity \xC3\x97" "80% \xC2\xB7 -10", channel_note_rule_text(make_notes(2, 80, -10)));
    // ---- the numbers of "Adjust channels"
    for (int value = 0; value < kChannelAdjustValueCount; ++value)
        for (int i = 0; i < kChannelAdjustNumberCount; ++i) {
            const ChannelAdjustInfo& info = channel_adjust_info(value, i);
            const std::string at = std::string(channel_adjust_value_name(value)) + " " + info.label + ": ";
            if (i != AdjustTranspose) {
                const engine::ChannelRule off;
                check(s, channel_adjust_number(off, value, i) == info.unchanged && with_channel_adjust_number(off, value, i, info.unchanged) == off, at + "the unchanged number is no change");
                for (int v : { info.minimum, info.maximum, 7 }) check(s, channel_adjust_number(with_channel_adjust_number(off, value, i, v), value, i) == v, at + "what is set is shown");
                check(s, with_channel_adjust_number(off, value, i, 99999) == with_channel_adjust_number(off, value, i, info.maximum), at + "kept inside the range");
            }
            int defaults = 0;
            for (const CommonEntry& e : channel_adjust_common_values(value, i, info.minimum, info.maximum, false, 7)) {
                defaults += e.is_default ? 1 : 0;
                check(s, e.is_current == (e.value == 7 && std::find(info.common.begin(), info.common.end(), 7) == info.common.end()), at + "the number in use is listed");
            }
            check(s, defaults == 1, at + "the list marks the default");
        }
    int number = 0;
    check(s, read_channel_adjust(AdjustScale, "80 %", number) && number == 80 && read_channel_adjust(AdjustTranspose, "+12", number) && number == 12 &&
        read_channel_adjust(AdjustShift, "-10", number) && number == -10, "typed numbers are read");
    check(s, !read_channel_adjust(AdjustTranspose, "x", number) && !read_channel_adjust(AdjustTranspose, "", number) && !read_channel_adjust(AdjustTranspose, "80%", number), "anything else is refused");
    eq(s, "signs", "+12 -5 0 80% -8192", channel_adjust_text(AdjustTranspose, 12) + " " + channel_adjust_text(AdjustShift, -5) + " " + channel_adjust_text(AdjustTranspose, 0) + " " +
        channel_adjust_text(AdjustScale, 80) + " " + channel_adjust_text(AdjustMinimum, -8192));
}
