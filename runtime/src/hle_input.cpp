// hle_input.cpp - the event broker: the OS service that delivers controller
// events to games. On a real 3DO it is a separate task with the message port
// "eventbroker". Here it is answered directly:
//
//   game  --SendMsg(EB_Configure)-->  broker     register as listener, reply
//   broker --SendMsg(EB_EventRecord)--> game     once per frame when the pad changes
//   game  --ReplyMsg-->               broker     message goes back to the pool
#include "hle_os.h"
#include "tdort/platform.h"
#include <algorithm>
#include <vector>

namespace tdort {

using namespace abi;

static uint32_t to_3do_pad(uint32_t host) {
    static const std::pair<uint32_t, uint32_t> map[] = {
        {PadUp, kCtlUp}, {PadDown, kCtlDown}, {PadLeft, kCtlLeft}, {PadRight, kCtlRight},
        {PadA, kCtlA}, {PadB, kCtlB}, {PadC, kCtlC}, {PadP, kCtlStart}, {PadX, kCtlX},
        {PadL, kCtlLeftShift}, {PadR, kCtlRightShift},
    };
    uint32_t out = 0;
    for (auto& [h, t] : map) if (host & h) out |= t;
    return out;
}

void Portfolio::install_input() {
    HleItem& p = new_item(ItemKind::MsgPort, kSubsysKernel, kNodeMsgPort, msgport::Size, "eventbroker", false);
    list_init(p.addr + msgport::Msgs, 0);
    broker_port_ = p.num;
    // Access, the OS's dialog server (one- and two-button messages, file
    // pickers), runs on every console and listens on the port "access".
    // Theo the Dinosaur (a Director player) shows its script messages
    // through it and quit when the port wasn't there; with a port that
    // nobody answered it would wait for ever. The stand-in answers each
    // request at once as if its first button were pressed and writes the
    // dialog's text to tdort.log. TDORT_OLD_NO_ACCESS=1: no "access" port.
    if (!std::getenv("TDORT_OLD_NO_ACCESS")) {
        HleItem& a = new_item(ItemKind::MsgPort, kSubsysKernel, kNodeMsgPort, msgport::Size, "access", false);
        list_init(a.addr + msgport::Msgs, 0);
        access_port_ = a.num;
    }
}

// A dialog request sent to Access: a tag list (tag, value pairs ending at
// tag 0); tag 1 is the kind of request, 7 and 8 the button labels (Theo's
// request 4 had tag 7 "OK"). Every tag whose value points at text is logged.
void Portfolio::access_receive(HleItem& msg, uint32_t data, uint32_t size) {
    const int32_t reply_to = msg.reply_port ? msg.reply_port : int32_t(r32(msg.addr + message::ReplyPort));
    uint32_t request = 0;
    std::string texts;
    for (uint32_t o = 0; data && o + 8 <= size && data + o + 8 <= kRamEnd; o += 8) {
        const uint32_t tag = r32(data + o), v = r32(data + o + 4);
        if (tag == 0) break;
        if (tag == 1) { request = v; continue; }
        if (v < 0x100 || v >= kRamEnd) continue;
        const std::string t = rstr(v).substr(0, 200);
        bool printable = t.size() >= 2;
        for (unsigned char ch : t) printable = printable && ch >= 0x20 && ch < 0x7F;
        if (printable) texts += " " + std::to_string(tag) + ":\"" + t + "\"";
    }
    rt.log("Access request %u, answered as if its first button were pressed:%s", request, texts.c_str());
    w32(msg.addr + message::Result, 0);
    if (HleItem* port = item(reply_to)) send_message(*port, msg);
}

uint32_t Portfolio::listener_signals() const {
    uint32_t s = 0;
    for (auto& l : listeners_)
        if (l.port > 0 && size_t(l.port) < items_.size()) s |= items_[size_t(l.port)].signal;
    return s;
}

bool Portfolio::blocking_port(int32_t port) const {
    for (auto& l : listeners_) if (l.port == port) return true;
    return false;
}

// A message the game sent to the broker. Returns true when handled.
bool Portfolio::broker_receive(HleItem& msg, uint32_t data, uint32_t size) {
    const uint32_t flavor = size >= 4 ? r32(data) : 0;
    int32_t reply_to = msg.reply_port ? msg.reply_port : int32_t(r32(msg.addr + message::ReplyPort));
    int32_t result = 0;
    if (flavor == kEbConfigure) {
        Listener l;
        l.port = reply_to;
        l.trigger = size >= evconfig::TriggerMask + 4 ? r32(data + evconfig::TriggerMask) : 0;
        l.capture = size >= evconfig::CaptureMask + 4 ? r32(data + evconfig::CaptureMask) : 0;
        // As the broker does: the listener's category and queue limit (1-20;
        // 3 unless asked). A listener seen for the first time that wants the
        // focus (LC_FocusListener, LC_FocusUI) takes it from the one that had
        // it. TDORT_OLD_BROKER=1: no categories or focus, 4 events a listener.
        if (size >= evconfig::Category + 4) l.category = r32(data + evconfig::Category);
        if (size >= evconfig::QueueMax + 4) {
            const int32_t qm = int32_t(r32(data + evconfig::QueueMax));
            if (qm > 0 && qm <= 20) l.queue_max = uint32_t(qm);
        }
        bool replaced = false;
        for (auto& e : listeners_)
            if (e.port == l.port) {
                l.fresh = e.fresh; l.held = e.held; l.lost = e.lost; l.told_focus = e.told_focus;
                if (l.queue_max == 3 && !(size >= evconfig::QueueMax + 4 && r32(data + evconfig::QueueMax) == 3)) l.queue_max = e.queue_max;
                e = l; replaced = true;
            }
        if (!replaced) {
            listeners_.push_back(l);
            if (!old_broker() && (l.category == 1 || l.category == 3)) broker_focus_ = l.port;
        }
        rt.log("event broker: listener port %d configured (category %u, trigger %08X, capture %08X, queue %u)%s", l.port, l.category,
               l.trigger, l.capture, l.queue_max, !old_broker() && broker_focus_ == l.port ? ", has the focus" : "");
    } else if (flavor == 13) {                 // EB_SetFocus { flavor, listener }: reply = the focused listener
        // Only a focus listener can take the focus (the broker's BADITEM otherwise).
        if (old_broker()) { if (size >= 8) broker_focus_ = int32_t(r32(data + 4)); result = broker_focus_; }
        else {
            const int32_t want = size >= 8 ? int32_t(r32(data + 4)) : 0;
            const Listener* w = nullptr;
            for (auto& e : listeners_) if (e.port == want) w = &e;
            if (w && (w->category == 1 || w->category == 3)) { broker_focus_ = want; result = want; }
            else result = int32_t(0xD563D001);       // MAKEEB(ER_SEVERE, ER_C_STND, ER_BadItem)
        }
    } else if (flavor == 15) {                 // EB_GetFocus: the focus listener, or 0
        result = old_broker() ? (broker_focus_ ? broker_focus_ : (listeners_.empty() ? 0 : listeners_.front().port)) : broker_focus_;
    } else if (flavor == 27) {                 // EB_DescribePods: one standard control pad, two with player 2's
        // Reply data goes in the message's own buffer: { EB_DescribePodsReply, count, PodDescription[] }.
        // (a pass-by-value message: its own area; else the buffer the sender gave)
        const uint32_t buf = msg.msg_buffer ? msg.msg_buffer : r32(msg.addr + message::DataPtr);
        const uint32_t room = msg.msg_buffer ? msg.msg_buffer_size : r32(msg.addr + message::DataPtrSize);
        constexpr uint32_t kPodSize = 40;
        const uint32_t pods = pad2_on_ ? 2 : 1, kLen = 8 + kPodSize * pods;
        if (buf && room >= kLen && guest_range_ok(buf, kLen)) {
            std::vector<uint8_t> z(kLen, 0);
            rt.mem.write_block(buf, z.data(), kLen);
            w32(buf, 28);                                   // EB_DescribePodsReply
            w32(buf + 4, pods);                             // pod count
            for (uint32_t k = 0; k < pods; ++k) {
                const uint32_t pod = buf + 8 + k * kPodSize;
                w8(pod + 0, uint8_t(k + 1));                // pod_Number
                w8(pod + 1, uint8_t(k + 1));                // pod_Position (daisy chain order)
                w32(pod + 4, 0x80);                         // pod_Type: control pad
                w32(pod + 8, 16);                           // pod_BitsIn
                w32(pod + 16, 0x80000000u);                 // POD_IsControlPad
                w8(pod + 20, uint8_t(k + 1));               // pod_GenericNumber[GENERIC_ControlPad]: first, second pad
            }
            w32(msg.addr + message::DataSize, kLen);
        } else {
            result = int32_t(0x81010108);                   // no room for the description (buffer too small)
        }
    } else {
        stub("event broker flavor " + std::to_string(flavor));
    }
    // Reply to the sender with the result, like ReplyMsg.
    w32(msg.addr + message::Result, uint32_t(result));
    if (HleItem* port = item(reply_to)) send_message(*port, msg);
    return true;
}

static constexpr uint32_t kEvGivingFocus = 19;   // EVENTNUM_GivingFocus

static constexpr uint32_t kEvLosingFocus = 20, kEvQueueOverflow = 72;

bool Portfolio::old_broker() { static const bool v = std::getenv("TDORT_OLD_BROKER") != nullptr; return v; }

static bool old_lost_events() { static const bool v = std::getenv("TDORT_OLD_LOST_EVENTS") != nullptr; return v; }

// Event messages sent to a listener that it hasn't replied to yet.
int Portfolio::unanswered(const Listener& l) const {
    int n = 0;
    for (const auto& [msg, dest] : broker_dest_)
        if (dest == l.port && std::find(broker_free_.begin(), broker_free_.end(), msg) == broker_free_.end()) ++n;
    return n;
}

void Portfolio::broker_post(Listener& l, uint32_t pad, uint32_t pad2) {
    if (!item(l.port)) return;
    const uint32_t wants = l.trigger | l.capture;
    const uint32_t pressed = pad & ~last_pad_, released = last_pad_ & ~pad;
    static const bool old_events = std::getenv("TDORT_OLD_PAD_EVENTS") != nullptr;
    std::vector<uint32_t> events;
    std::vector<uint8_t> pods;              // which control pad each event is about (1, 2); filled at the end
    const bool was_fresh = l.fresh;
    // Who hears the pad, as the broker decides (TriggerListener): nobody in
    // LC_NoSeeUm; a focus listener (LC_FocusListener, LC_FocusUI) only while
    // it has the focus; an observer always. A change of focus is told to the
    // listener (Giving/Losing Focus, if it asks). Here every listener used to
    // get every pad event, and "giving focus" went to each new listener.
    const bool focused = l.port == broker_focus_;
    const bool hears_pad = old_broker() || l.category == 2 || ((l.category == 1 || l.category == 3) && focused);
    bool focus_news = false;
    if (old_broker()) {
        // "Giving focus" (event 19) once when the listener starts: games that ask
        // for it (Slam 'n Jam) ignore the pad until they have the focus.
        if ((wants & ev_bit(kEvGivingFocus)) && l.fresh) events.push_back(kEvGivingFocus);
    } else if (l.category != 0 && focused != l.told_focus) {
        l.told_focus = focused;
        focus_news = true;
        if (focused && (l.trigger & ev_bit(kEvGivingFocus))) events.push_back(kEvGivingFocus);
        if (!focused && (l.trigger & ev_bit(kEvLosingFocus))) events.push_back(kEvLosingFocus);
    }
    if (!hears_pad) {
        // Buttons held now are not news to it when it gets the focus later.
        if (l.fresh) { static const bool oh = std::getenv("TDORT_OLD_HELD_BUTTONS") != nullptr; l.held = oh ? 0 : pad; }
        l.held &= pad;
        l.fresh = false;
        if (events.empty()) return;
    } else {
    // "Control button data arrived" is sent on every poll of the pads, not
    // only on changes: Slam 'n Jam reads the pad state from these events.
    // As the broker: a message goes out only when a pad event is in the
    // listener's trigger mask; events it only captures ride along with it.
    const uint32_t mask = old_broker() ? wants : l.trigger;
    // "Control button update" is news of a change: a new listener gets none
    // until the pad changes. Gex's film player listens for updates and stops
    // the film on the first one; sent one as it started, it quit before its
    // first picture and the game went straight to its menu, 50 seconds ahead
    // of the console. TDORT_OLD_FIRST_UPDATE=1: a new listener gets one at once.
    static const bool old_first = std::getenv("TDORT_OLD_FIRST_UPDATE") != nullptr;
    const bool upd = pad != last_pad_ || (old_first && l.fresh);
    // Events were dropped because the listener's queue was full: as soon as it
    // has room again the broker sends "event queue overflow" and an update
    // frame with the buttons as they are now, without waiting for the pad to
    // change. Wolfenstein 3D doesn't read the pad while it loads; a release
    // dropped then left the button held for the game until the next press, and
    // it went straight through its Select Scenario menu.
    // TDORT_OLD_LOST_EVENTS=1: told at the pad's next change.
    const bool recover = l.lost && !old_broker() && !old_lost_events() && unanswered(l) < int(l.queue_max);
    const bool trig = recover || (mask & ev_bit(kEvControlArrived)) || ((mask & ev_bit(kEvControlPressed)) && pressed) ||
                      ((mask & ev_bit(kEvControlReleased)) && released) ||
                      ((mask & ev_bit(kEvControlUpdate)) && upd);
    if (trig || focus_news) {
    if (wants & ev_bit(kEvControlArrived)) events.push_back(kEvControlArrived);
    if ((wants & ev_bit(kEvControlPressed)) && pressed) events.push_back(kEvControlPressed);
    if ((wants & ev_bit(kEvControlReleased)) && released) events.push_back(kEvControlReleased);
    if (recover || ((wants & ev_bit(kEvControlUpdate)) && upd)) events.push_back(kEvControlUpdate);
    }
    // Buttons already held when the listener starts are left out of its
    // update frames until they are let go: the console's broker only reports
    // changes, so a new listener does not see a button that was pressed
    // before it existed. Sewer Shark makes a new listener as it leaves its
    // pause screen; seeing Start still held, it paused again at once and
    // never left the pause. TDORT_OLD_HELD_BUTTONS=1: report them.
    static const bool old_held = std::getenv("TDORT_OLD_HELD_BUTTONS") != nullptr;
    if (l.fresh) l.held = old_held ? 0 : pad;
    l.held &= pad;
    l.fresh = false;
    pods.assign(events.size(), 1);
    // Player 2: the second pad's events, the same way, in the same message
    // (each frame says which pad: pod number and generic position 2).
    if (pad2_on_) {
        const uint32_t pr2 = pad2 & ~last_pad2_, rl2 = last_pad2_ & ~pad2;
        const bool upd2 = pad2 != last_pad2_;
        const bool trig2 = (mask & ev_bit(kEvControlArrived)) || ((mask & ev_bit(kEvControlPressed)) && pr2) ||
                           ((mask & ev_bit(kEvControlReleased)) && rl2) || ((mask & ev_bit(kEvControlUpdate)) && upd2);
        if (trig2) {
            auto add = [&](uint32_t ev) { events.push_back(ev); pods.push_back(2); };
            if (wants & ev_bit(kEvControlArrived)) add(kEvControlArrived);
            if ((wants & ev_bit(kEvControlPressed)) && pr2) add(kEvControlPressed);
            if ((wants & ev_bit(kEvControlReleased)) && rl2) add(kEvControlReleased);
            if ((wants & ev_bit(kEvControlUpdate)) && upd2) add(kEvControlUpdate);
        }
        if (was_fresh) l.held2 = old_held ? 0 : pad2;
        l.held2 &= pad2;
    }
    }
    if (events.empty()) return;
    pods.resize(events.size(), 1);          // focus and overflow events: pad 1

    // A listener that is not reading its port (Madden's boot program waits
    // while its front end runs) keeps at most 4 unread events; the rest are
    // dropped for it alone. Otherwise it took the whole pool, and the front
    // end's own listener got no input at the Game Setup screen.
    const int outstanding = unanswered(l);
    // As the broker: at most the listener's queue limit of unanswered
    // messages; past it events are dropped, and the next message it gets
    // starts with "event queue overflow". (TDORT_OLD_BROKER=1: 4, silently.)
    if (old_broker()) { if (outstanding >= 4) return; }
    else {
        if (outstanding >= int(l.queue_max)) { l.lost = true; return; }
        // (pods goes along: left as it was, the last event of the message had no
        // pad number and the game skipped it, the button state it needed.)
        if (l.lost) { events.insert(events.begin(), kEvQueueOverflow); pods.insert(old_lost_events() ? pods.end() : pods.begin(), uint8_t(0)); l.lost = false; }
    }

    // Message + buffer from the pool: 8 in flight per listener at most.
    int32_t m;
    if (!broker_free_.empty()) { m = broker_free_.back(); broker_free_.pop_back(); }
    else if (broker_buf_.size() < 8 * std::max<size_t>(1, listeners_.size())) {
        HleItem& msg = new_item(ItemKind::Message, kSubsysKernel, kNodeMessage, message::Size, "", false);
        msg.owner_task = 0;      // the broker's own: not deleted when the task that happened to be running ends
        msg.reply_port = broker_port_;
        w32(msg.addr + message::ReplyPort, uint32_t(broker_port_));
        m = msg.num;
        broker_buf_[m] = rt.hle_alloc(4 + evframe::PadFrameSize * 12);  // up to 11 events (two pads) and the end frame
    } else { l.lost = true; return; }   // game is not consuming events: drop (queue overflow)

    // The broker is a task of its own: sending the message, the switch to the
    // game and back for its reply and collecting that take 10,208 clocks on
    // the reference emulator, about 7,000 more than the game's own part here.
    // Slam 'n Jam '95 asks for an event every field, and its demo game's
    // pictures were done early: the console takes 3 fields, not 2, for the
    // busiest ones. TDORT_OLD_EVENT_COST=1: no such time.
    static const bool old_event_cost = std::getenv("TDORT_OLD_EVENT_COST") != nullptr;
    if (c.real_timing && !old_event_cost) c.cycles += 7000;

    const uint32_t buf = broker_buf_[m];
    if (rt.cfg.trace) {
        std::string ev_list;
        for (uint32_t ev : events) ev_list += " " + std::to_string(ev);
        rt.log("event broker: to port %d events%s (pad %08X)", l.port, ev_list.c_str(), pad);
    }
    w32(buf, kEbEventRecord);
    uint32_t off = 4;
    if (events.size() > 11) { events.resize(11); pods.resize(11); }
    for (size_t k_ev = 0; k_ev < events.size(); ++k_ev) {
        const uint32_t ev = events[k_ev];
        const uint8_t pod = pods[k_ev];
        const uint32_t f = buf + off;
        for (uint32_t k = 0; k < evframe::PadFrameSize; k += 4) w32(f + k, 0);
        w32(f + evframe::ByteCount, evframe::PadFrameSize);
        w32(f + evframe::TimeStamp, frame_no_);
        w8(f + evframe::EventNumber, uint8_t(ev));
        w8(f + evframe::PodNumber, pod);
        w8(f + evframe::PodPosition, pod);
        w8(f + evframe::GenericPosition, pod);
        w8(f + evframe::Trigger, (ev <= 32 && (l.trigger & ev_bit(ev))) ? 1 : 0);
        // As the console's control pad driver: a "pressed" frame holds only the
        // buttons that just went down, a "released" frame only those that just
        // came up; update/arrived frames hold the whole pad. (Corpse Killer
        // clears held buttons from released frames; with the whole pad there
        // its gun kept firing and the crosshair kept moving.)
        uint32_t data = pod == 2 ? pad2 & ~l.held2 : pad & ~l.held;
        if (ev == kEvGivingFocus || ev == kEvLosingFocus || ev == kEvQueueOverflow) data = 0;
        else if (!old_events) {
            if (ev == kEvControlPressed) data = pod == 2 ? pad2 & ~last_pad2_ : pressed;
            else if (ev == kEvControlReleased) data = pod == 2 ? last_pad2_ & ~pad2 : released;
        }
        w32(f + evframe::EventData, data);
        off += evframe::PadFrameSize;
    }
    for (uint32_t k = 0; k < evframe::PadFrameSize; k += 4) w32(buf + off + k, 0);   // terminating frame
    off += evframe::PadFrameSize;

    // Look items up only now: creating the message above can grow the item
    // table and move it, so an HleItem pointer taken earlier would dangle.
    HleItem* port = item(l.port);
    HleItem* msg = item(m);
    if (!port || !msg) return;
    w32(msg->addr + message::DataPtr, buf);
    w32(msg->addr + message::DataSize, off);
    w32(msg->addr + message::Result, 0);
    broker_dest_[m] = l.port;
    send_message(*port, *msg);
}

// A listener whose task has ended never replies to its event messages. Left
// in place, every pad change would cost one of the 8 pooled messages, and
// after eight the broker stops delivering to anyone. Alone in the Dark's
// menus ignored the pad that way: the intro movie player had registered
// as a listener and exited. Drop such listeners and take their messages back.
void Portfolio::drop_dead_listeners() {
    for (auto it = listeners_.begin(); it != listeners_.end();) {
        HleItem* port = item(it->port);
        HleItem* owner = port && port->owner_task ? item(port->owner_task) : nullptr;
        const bool dead = !port || !port->alive || (port->owner_task && (!owner || !owner->alive));
        if (!dead) { ++it; continue; }
        int reclaimed = 0;
        for (auto& [m, dest] : broker_dest_) {
            if (dest != it->port) continue;
            if (std::find(broker_free_.begin(), broker_free_.end(), m) != broker_free_.end()) continue;
            if (port) { auto& q = port->queue; q.erase(std::remove(q.begin(), q.end(), m), q.end()); }
            if (HleItem* msg = item(m)) msg->in_port = 0;
            broker_free_.push_back(m);
            ++reclaimed;
        }
        rt.log("event broker: listener port %d dropped (its task ended), %d message(s) reclaimed", it->port, reclaimed);
        const bool had_focus = it->port == broker_focus_;
        it = listeners_.erase(it);
        // The focus passes on to the latest focus listener, as in the broker.
        if (had_focus && !old_broker()) {
            broker_focus_ = 0;
            for (auto r = listeners_.rbegin(); r != listeners_.rend(); ++r)
                if (r->category == 1 || r->category == 3) { broker_focus_ = r->port; break; }
            if (broker_focus_) rt.log("event broker: focus passes to listener port %d", broker_focus_);
        }
    }
}

void Portfolio::frame(uint32_t host_pad, uint32_t host_pad2, bool pad2_on) {
    ++frame_no_;
    if (graphics_base_) w32(graphics_base_ + graffolio::VBLNumber, frame_no_);   // vertical blank count
    for (auto it = phantom_children_.begin(); it != phantom_children_.end();) {
        if (int32_t(frame_no_ - it->end_frame) >= 0) {
            if (HleItem* t = item(it->item)) t->alive = false;
            raise_signal(it->parent, 0x10 /*SIGF_DEADTASK*/);
            it = phantom_children_.erase(it);
        } else ++it;
    }
    for (auto it = timed_signals_.begin(); it != timed_signals_.end();) {
        if (int32_t(audio_ticks() - it->at_ticks) >= 0) { raise_signal(it->task, it->mask); it = timed_signals_.erase(it); }
        else ++it;
    }
    wake_tasks();
    const uint32_t pad = to_3do_pad(host_pad);
    // Player 2 (a second controller). TDORT_OLD_ONE_PAD=1: never a second pad.
    static const bool one_pad = std::getenv("TDORT_OLD_ONE_PAD") != nullptr;
    if (pad2_on && !one_pad && !pad2_on_) rt.log("event broker: a second control pad is plugged in (player 2)");
    pad2_on_ = pad2_on && !one_pad;
    const uint32_t pad2 = pad2_on_ ? to_3do_pad(host_pad2) : 0;
    drop_dead_listeners();
    for (auto& l : listeners_) broker_post(l, pad, pad2);
    last_pad_ = pad;
    last_pad2_ = pad2;
}

} // namespace tdort
