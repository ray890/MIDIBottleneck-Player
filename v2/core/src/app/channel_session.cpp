// Port of the Channels parts of v1 MainForm.cs and the request flow of ChannelMonitorForm.cs.
#include "midibn/app/channel_session.h"

#include <atomic>
#include <climits>

namespace midibn {
namespace app {

namespace {

const char kLoadingMessage[] = "Loading new MIDI\xE2\x80\xA6";   // U+2026
const char kNoSongMessage[] = "No MIDI file is loaded.";

std::string error_text(const engine::EngineError& error)
{
    return !error.message.empty() ? error.message : error.type;
}

} // namespace

ChannelSession::ChannelSession(const Host& host)
    : host_(host), model_(host.culture), editor_(model_, *this, host.culture), inbox_(std::make_shared<Inbox>())
{
    inbox_->wake = host.wake;
}

ChannelSession::~ChannelSession()
{
    {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->closed = true;
        inbox_->items.clear();
    }
    stop();
}

void ChannelSession::stop()
{
    // v1 FormClosed / CloseChannelMonitor (only while this window had monitoring on, so that a window
    // opened after it keeps its own).
    if (monitoring_ && host_.engine) host_.engine->set_monitoring(false);
    monitoring_ = false;
}

// ---------------------------------------------------------------- following the player

void ChannelSession::start(const ChannelSongInfo& info)
{
    host_.engine->set_monitoring(true);
    monitoring_ = true;
    cached_song_ = nullptr;
    cached_index_ = -1;
    ++view_revision_;
    if (!info.has_song) {
        ChannelGridChanges changes;
        model_.detach(kNoSongMessage, &changes);
        changes_.mark_all();
        return;
    }
    model_.attach(info.file_name);
    attached_file_ = info.file_name;
    attached_revision_ = info.song_revision;
    update_source_readouts(info);
    update_song_readouts(info);
    update_snapshot_now();
    if (info.chase_enabled)
        host_.engine->chase_state_for_new_monitor(make_completion(Completion::MonitorChase, -1, ChannelAttribute::BankMsb));
    changes_.mark_all();
}

void ChannelSession::detach(const std::string& message)
{
    if (!model_.detached() || model_.detached_message() != message) {
        editor_.close(false);
        ChannelGridChanges changes;
        model_.detach(message, &changes);
        changes_.mark_all();
        last_snapshot_.reset();
        snapshot_dirty_ = true;
        cached_song_ = nullptr;
        cached_index_ = -1;
        ++view_revision_;
    }
    if (monitoring_) {
        host_.engine->set_monitoring(false);   // v1 UnloadCurrentSong(preserve): SetChannelMonitoring(false)
        monitoring_ = false;
    }
}

void ChannelSession::attach(const std::string& fileName, uint64_t songRevision)
{
    // v1 MainForm after a successful load: SetChannelMonitoring(true), AttachSong, UpdateSnapshot.
    host_.engine->set_monitoring(true);
    monitoring_ = true;
    model_.attach(fileName);
    attached_file_ = fileName;
    clear_selection();   // another song: the selection ends
    for (int c = 0; c < 16; ++c)
        for (int a = 0; a < kChannelAttributeCount; ++a) model_.clear_refused(c, static_cast<ChannelAttribute>(a));
    song_cached_index_ = -1;
    attached_revision_ = songRevision;
    last_snapshot_.reset();
    snapshot_dirty_ = true;
    cached_song_ = nullptr;
    cached_index_ = -1;
    changes_.mark_all();
    ++view_revision_;
}

void ChannelSession::report_chase_result(int channel, ChannelAttribute attribute, const std::string& error)
{
    engine::EngineError e;
    if (!error.empty()) e = engine::EngineError::make("Exception", error);
    add_chase_completion(channel, attribute, e);
    pump();
}

void ChannelSession::update_source_readouts(const ChannelSongInfo& info)
{
    if (info.source == nullptr) return;
    if (!info.chase_enabled) {
        if (model_.has_source_readouts()) {
            model_.set_source_readouts(nullptr);
            snapshot_dirty_ = true;
        }
        cached_index_ = -1;
        return;
    }
    int32_t exclusive = info.source->events.lower_bound_by_time(info.position_us);
    if (info.source == cached_song_ && info.song_revision == cached_revision_ && exclusive == cached_index_) return;
    if (info.source->chase_index == nullptr) return;
    std::array<ChannelReadout, 16> readouts = info.source->chase_index->attribute_readouts(exclusive);
    model_.set_source_readouts(&readouts);
    cached_song_ = info.source;
    cached_revision_ = info.song_revision;
    cached_index_ = exclusive;
    snapshot_dirty_ = true;
}

void ChannelSession::set_show_song_values(bool show)
{
    if (model_.show_song_values() == show) return;
    model_.set_show_song_values(show);
    song_cached_index_ = -1;
    snapshot_dirty_ = true;
    changes_.mark_all();
}

// The song's own values at the playing position, whatever the "chase MIDI state" setting is (only needed while shown).
void ChannelSession::update_song_readouts(const ChannelSongInfo& info)
{
    if (!model_.show_song_values() || info.source == nullptr || info.source->chase_index == nullptr) return;
    int32_t exclusive = info.source->events.lower_bound_by_time(info.position_us);
    if (info.source == song_cached_song_ && info.song_revision == song_cached_revision_ && exclusive == song_cached_index_) return;
    std::array<ChannelReadout, 16> readouts = info.source->chase_index->attribute_readouts(exclusive);
    model_.set_song_readouts(&readouts);
    song_cached_song_ = info.source;
    song_cached_revision_ = info.song_revision;
    song_cached_index_ = exclusive;
    snapshot_dirty_ = true;
}

void ChannelSession::update_snapshot_now()
{
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> snapshot = host_.engine->snapshot();
    if (!snapshot) return;
    last_snapshot_ = snapshot;
    snapshot_dirty_ = false;
    model_.update_snapshot(*snapshot, &changes_);
}

void ChannelSession::sync(const ChannelSongInfo& info)
{
    if (info.loading) {
        detach(kLoadingMessage);
        return;
    }
    if (!info.has_song) {
        detach(info.absent_message.empty() ? std::string(kNoSongMessage) : info.absent_message);
        return;
    }
    if (model_.detached()) {
        attach(info.file_name, info.song_revision);   // v1 after a successful load
    }
    else if (info.song_revision != attached_revision_) {
        // Re-routed (or replaced without being seen loading): the readouts must be rebuilt.
        attached_revision_ = info.song_revision;
        cached_song_ = nullptr;
        cached_index_ = -1;
        snapshot_dirty_ = true;
        if (info.file_name != attached_file_) {
            attached_file_ = info.file_name;
            clear_selection();   // another song
            model_.attach(info.file_name);
            ++view_revision_;
        }
    }
    update_source_readouts(info);
    update_song_readouts(info);
    std::shared_ptr<const engine::ChannelPlaybackSnapshot> snapshot = host_.engine->snapshot();
    if (snapshot && (snapshot != last_snapshot_ || snapshot_dirty_)) {
        last_snapshot_ = snapshot;
        snapshot_dirty_ = false;
        model_.update_snapshot(*snapshot, &changes_);
    }
}

void ChannelSession::rebuild()
{
    model_.refresh_from_last(&changes_);
    changes_.mark_all();
}

// ---------------------------------------------------------------- completions

engine::ChannelControlCompletion ChannelSession::make_completion(Completion::Kind kind, int channel,
    ChannelAttribute attribute)
{
    std::shared_ptr<Inbox> inbox = inbox_;
    std::shared_ptr<std::atomic<int> > done = std::make_shared<std::atomic<int> >(0);
    return [inbox, done, kind, channel, attribute](const engine::EngineError& error) {
        if (done->exchange(1) != 0) return;
        std::function<void()> wake;
        {
            std::lock_guard<std::mutex> lock(inbox->mutex);
            if (inbox->closed) return;
            Completion c;
            c.kind = kind;
            c.channel = channel;
            c.attribute = attribute;
            c.error = error.ok() ? std::string() : error_text(error);
            inbox->items.push_back(c);
            wake = inbox->wake;
        }
        if (wake) wake();
    };
}

void ChannelSession::add_chase_completion(int channel, ChannelAttribute attribute, const engine::EngineError& error)
{
    make_completion(Completion::Chase, channel, attribute)(error);
}

void ChannelSession::pump()
{
    std::vector<Completion> items;
    {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        items.swap(inbox_->items);
    }
    for (size_t i = 0; i < items.size(); ++i) {
        const Completion& c = items[i];
        if (c.kind == Completion::Chase) {
            // The snapshot refresh MainForm queues, then v1 CompleteHistoricalChase's feedback (shown last so
            // that the refresh does not replace the cell tooltip it sets).
            update_snapshot_now();
            if (!c.error.empty() && c.channel >= 0 && c.channel < 16)
                show_feedback(c.channel, channel_column_for_attribute(c.attribute), c.error);
        }
        else {
            update_snapshot_now();
            if (!c.error.empty()) {
                ChannelFeedback f;
                f.kind = ChannelFeedback::MonitorStatus;
                f.text = "Could not refresh MIDI state: " + c.error;
                f.milliseconds = 3500;
                feedback_.push_back(f);
            }
        }
    }
}

void ChannelSession::control_failed(int channel, ChannelAttribute attribute, const std::string& message, bool mute)
{
    if (!mute && channel >= 0 && channel < 16 && model_.is_forced(channel, attribute))
        model_.set_refused(channel, attribute, message);   // the cross on a forced cell (item 3)
    update_snapshot_now();
    if (channel < 0 || channel >= 16) return;
    show_feedback(channel, mute ? static_cast<int>(ColChannel) : channel_column_for_attribute(attribute), message);
}

void ChannelSession::show_feedback(int channel, int column, const std::string& message, bool persistTooltip)
{
    if (message.empty()) return;
    if (persistTooltip) model_.set_cell_tooltip(channel, column, message);
    ChannelFeedback f;
    f.kind = ChannelFeedback::CellTip;
    f.channel = channel;
    f.column = column;
    f.text = message;
    f.milliseconds = 2500;
    feedback_.push_back(f);
}

// ---------------------------------------------------------------- requests

std::vector<int> ChannelSession::targets_for(int channel) const
{
    if (selection_.is_selected(channel)) return selection_.channels();
    return std::vector<int>(1, channel);
}

void ChannelSession::mark_selection_changed(uint16_t channels)
{
    for (int c = 0; c < 16; ++c)
        if ((channels >> c) & 1u) changes_.rows[static_cast<size_t>(c)] |= static_cast<uint16_t>(1u << ColChannel);
}

bool ChannelSession::clear_selection()
{
    if (selection_.empty()) return false;
    mark_selection_changed(selection_.clear());
    return true;
}

void ChannelSession::header_clicked(int column)
{
    if (column == ColChannel) mark_selection_changed(selection_.toggle_all());
}

std::string ChannelSession::request_override(int channel, ChannelAttribute attribute, int value)
{
    // An override applied while several channels are selected applies to all selected channels.
    std::vector<int> targets = targets_for(channel);
    std::string first;
    for (size_t i = 0; i < targets.size(); ++i) {
        int t = targets[i];
        // A release only concerns the channels that are forced (the clicked one is always sent, as before).
        if (value == INT32_MIN && t != channel && !model_.is_forced(t, attribute)) continue;
        std::string e = request_override_one(t, attribute, value);
        if (!e.empty() && first.empty()) first = e;
    }
    return first;
}

std::string ChannelSession::request_override_one(int channel, ChannelAttribute attribute, int value)
{
    model_.clear_refused(channel, attribute);   // a new value or a release ends an earlier refusal
    engine::EngineError error = host_.engine->set_override(channel, attribute, value);
    update_snapshot_now();
    if (!error.ok()) return error_text(error);
    note_request();
    if (host_.overrides_changed) host_.overrides_changed();
    return std::string();
}

std::string ChannelSession::request_rule(int channel, ChannelAttribute attribute, const engine::ChannelRule& rule)
{
    std::string first;
    for (int t : targets_for(channel)) {
        if (model_.rule(t, attribute) == rule) continue;
        const engine::EngineError error = host_.engine->set_rule(t, attribute, rule);
        if (!error.ok() && first.empty()) first = error_text(error);
    }
    update_snapshot_now();
    note_request();
    return first;
}

std::string ChannelSession::request_adjustment(uint16_t channels, int value, int number, int n)
{
    std::string first;
    for (int c = 0; c < 16; ++c) {
        if (((channels >> c) & 1) == 0) continue;
        engine::EngineError error;
        if (number == AdjustTranspose || value == AdjustVelocity) {
            const ChannelAdjustInfo& info = channel_adjust_info(value, number);
            const engine::ChannelNoteRule before = model_.note_rule(c);
            engine::ChannelNoteRule rule = before;
            if (number == AdjustTranspose) rule.key_shift = static_cast<int16_t>(std::max(info.minimum, std::min(info.maximum, n)));
            else rule.velocity = with_channel_adjust_number(before.velocity, value, number, n);
            if (rule == before) continue;
            error = host_.engine->set_note_rule(c, rule);
        }
        else {
            const ChannelAttribute attribute = channel_adjust_attribute(value);
            const engine::ChannelRule before = model_.rule(c, attribute), rule = with_channel_adjust_number(before, value, number, n);
            if (rule == before) continue;
            error = host_.engine->set_rule(c, attribute, rule);
        }
        if (!error.ok() && first.empty()) first = error_text(error);
    }
    update_snapshot_now();
    note_request();
    return first;
}

void ChannelSession::undo_changes(int channel)
{
    for (int c = channel < 0 ? 0 : channel; c <= (channel < 0 ? 15 : channel) && c < 16; ++c) {
        const std::vector<int> targets = channel < 0 ? std::vector<int>(1, c) : targets_for(c);
        for (int a = 0; a < kChannelAttributeCount; ++a) {
            const ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
            if (!model_.is_forced(c, attribute) && !model_.is_ruled(c, attribute)) continue;
            for (int t : targets) {
                std::string error;
                if (model_.is_forced(t, attribute)) error = request_override_one(t, attribute, INT32_MIN);
                if (model_.is_ruled(t, attribute)) {
                    const engine::EngineError e = host_.engine->set_rule(t, attribute, engine::ChannelRule());
                    if (!e.ok() && error.empty()) error = error_text(e);
                }
                if (!error.empty()) show_feedback(t, channel_column_for_attribute(attribute), error, false);
            }
        }
        const engine::ChannelNoteRule notes = model_.note_rule(c);
        if (!notes.active()) continue;
        for (int t : targets) {
            const engine::ChannelNoteRule before = model_.note_rule(t);
            engine::ChannelNoteRule rule = before;
            if (notes.key_shift != 0) rule.key_shift = 0;
            if (notes.velocity.active()) rule.velocity = engine::ChannelRule();
            if (rule == before) continue;
            const engine::EngineError e = host_.engine->set_note_rule(t, rule);
            if (!e.ok()) show_feedback(t, ColKeysDown, error_text(e), false);
        }
    }
    update_snapshot_now();
    note_request();
}

ChannelPreset ChannelSession::capture_preset(const std::string& name) const
{
    return capture_channel_preset(name, model_, selection_.empty() ? static_cast<uint16_t>(0xFFFF) : selection_.mask());
}

PresetApplyResult ChannelSession::apply_preset(const ChannelPreset& preset, PresetMode mode)
{
    PresetApplyResult result;
    if (model_.detached() || !model_.has_snapshot()) {
        result.error = "No MIDI file is loaded.";
    }
    else {
        const bool release = preset.release_all || mode == PresetMode::ReleaseOthersFirst;
        for (int c = 0; c < 16; ++c) {
            const bool covered = ((preset.covered >> c) & 1u) != 0;
            for (int a = 0; a < kChannelAttributeCount; ++a) {
                ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
                int32_t value = covered ? preset.value(c, attribute) : ChannelPreset::kNone;
                if (value != ChannelPreset::kNone) {
                    std::string e = request_override_one(c, attribute, value);
                    if (e.empty()) ++result.values_set;
                    else if (result.error.empty()) result.error = e;
                }
                else if (release && model_.is_forced(c, attribute)) {
                    std::string e = request_override_one(c, attribute, INT32_MIN);
                    if (e.empty()) ++result.values_released;
                    else if (result.error.empty()) result.error = e;
                }
            }
            if (preset.sets_enabled && covered) {
                bool wantEnabled = ((preset.off_mask >> c) & 1u) == 0;
                if (model_.row_enabled(c) != wantEnabled) {
                    std::string e = request_enabled_one(c, wantEnabled);
                    if (e.empty()) ++result.channels_switched;
                    else if (result.error.empty()) result.error = e;
                }
            }
        }
    }
    ChannelFeedback f;
    f.kind = ChannelFeedback::MonitorStatus;
    f.text = describe_preset_result(preset, result);
    f.milliseconds = 6000;
    feedback_.push_back(f);
    changes_.mark_all();
    return result;
}

std::string ChannelSession::request_historical_chase(int channel, ChannelAttribute attribute)
{
    // The completion carries the outcome (errors included); only a failure to submit comes back here.
    engine::ChannelControlCompletion completion = make_completion(Completion::Chase, channel, attribute);
    engine::EngineError error = host_.engine->chase_latest(channel, attribute, completion);
    note_request();
    if (!error.ok()) completion(error);   // v1: request.Complete(ex)
    pump();
    return error.ok() ? std::string() : error_text(error);
}

std::string ChannelSession::request_enabled(int channel, bool enabled)
{
    std::vector<int> targets = targets_for(channel);
    std::string first;
    for (size_t i = 0; i < targets.size(); ++i) {
        std::string e = request_enabled_one(targets[i], enabled);
        if (!e.empty() && first.empty()) first = e;
    }
    return first;
}

std::string ChannelSession::request_enabled_one(int channel, bool enabled)
{
    engine::EngineError error = host_.engine->set_enabled(channel, enabled);
    update_snapshot_now();
    note_request();
    return error.ok() ? std::string() : error_text(error);
}

bool ChannelSession::cell_mouse_down(int row, int column, Button button, int screenX, int screenY,
    const std::string& typedText, bool ctrl, bool shift)
{
    if (row < 0 || row >= 16 || column < 0 || column >= kChannelColumnCount) return false;
    if (column == ColChannel) {
        hide_editor(true, typedText);
        if (button == Button::Left && (ctrl || shift)) {
            mark_selection_changed(ctrl ? selection_.toggle(row) : selection_.select_range(row));
            return false;
        }
        if (button == Button::Left && model_.has_snapshot()) {
            std::string error = request_enabled(row, !model_.channel_state(row).enabled);
            if (!error.empty()) show_feedback(row, ColChannel, error);
        }
        return false;
    }
    const ChannelColumnInfo& info = channel_column_info(column);
    if (!info.is_attribute) {
        hide_editor(true, typedText);
        return false;
    }
    ChannelAttribute attribute = info.attribute;
    if (button == Button::Right) {
        // On a selected channel the release (or restore) applies to every selected channel.
        std::vector<int> targets = targets_for(row);
        for (size_t i = 0; i < targets.size(); ++i) {
            int t = targets[i];
            const bool ruled = model_.is_ruled(t, attribute);
            if (model_.is_forced(t, attribute)) {
                std::string error = request_override_one(t, attribute, INT32_MIN);
                if (!error.empty()) show_feedback(t, column, error, false);   // v1 dropped this error
            }
            else if (!ruled && model_.is_historical(t, attribute)) {
                if (!model_.channel_state(t).enabled)
                    show_feedback(t, column, "Enable the channel before restoring its source value.");
                else
                    request_historical_chase(t, attribute);
            }
            if (ruled) {   // back to the song: the rule goes too, and the song's own value is sent again
                const engine::EngineError error = host_.engine->set_rule(t, attribute, engine::ChannelRule());
                update_snapshot_now();
                note_request();
                if (!error.ok()) show_feedback(t, column, error_text(error), false);
            }
        }
        hide_editor(true, typedText);
        return false;
    }
    editor_.open(row, attribute);
    editor_.pointer_down(screenX, screenY);
    return true;
}

void ChannelSession::hide_editor(bool commitTyped, const std::string& typedText)
{
    editor_.close(commitTyped, typedText);
}

ChannelGridChanges ChannelSession::take_changes()
{
    ChannelGridChanges out = changes_;
    changes_ = ChannelGridChanges();
    return out;
}

std::vector<ChannelFeedback> ChannelSession::take_feedback()
{
    std::vector<ChannelFeedback> out;
    out.swap(feedback_);
    return out;
}

void ChannelSession::follow_up_tick()
{
    if (follow_up_ > 0) --follow_up_;
}

} // namespace app
} // namespace midibn
