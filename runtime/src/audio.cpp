// audio.cpp - host implementation of the 3DO audio DSP instruments (see audio.h).
#include "tdort/audio.h"
#include "tdort/memory.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <memory>
#include <set>
#include <cstdio>
#include <cstdlib>

namespace tdort {

static bool old_dsp_blocks();                         // measured DSP blocks (below)
static bool old_patch_links();
static bool old_patch_sampler();
static bool old_patch_blocks();
static float console_noise(uint32_t seed, uint32_t n);
static const std::vector<float>& console_noise_table();

// ---------------------------------------------------------------------------
// instruments by name
// ---------------------------------------------------------------------------

static std::string base_name(const std::string& path) {
    std::string n = path;
    if (size_t s = n.find_last_of("/\\"); s != std::string::npos) n = n.substr(s + 1);
    for (auto& ch : n) ch = char(std::tolower(uint8_t(ch)));
    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".dsp") == 0) n.resize(n.size() - 4);
    return n;
}

static bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

Audio::Kind Audio::classify(const std::string& tmpl, bool* fixed, bool* half, bool* stereo, int* inputs) {
    const std::string n = base_name(tmpl);
    *fixed = has(n, "fixed"); *half = has(n, "half"); *stereo = has(n, "stereo"); *inputs = 0;
    if (has(n, "mixer")) {
        // mixerNxM: N inputs, M outputs.
        size_t p = n.find("mixer") + 5;
        *inputs = std::max(1, std::atoi(n.c_str() + p));
        *stereo = has(n, "x2");
        return Kind::Mixer;
    }
    if (has(n, "directout") || has(n, "dacout") || n == "output") { *inputs = 2; *stereo = true; return Kind::Output; }
    // Sample players: sampler, varmono8/16, fixedmono8/16, fixedstereo8/16,
    // halfmono8/16, halfstereo8/16, the SDX2 / ADPCM decoders...
    if (has(n, "sampl") || has(n, "mono") || has(n, "stereo") || has(n, "dcsq") || has(n, "sqxd") ||
        has(n, "sqs2") || has(n, "adpcm") || has(n, "sdx") || has(n, "spool")) {
        if (*half) *fixed = true;     // half-rate players run at a fixed 22050 Hz
        // The system's full-rate SDX2 and ADPCM decoders (dcsqxdmono,
        // dcsqxdstereo, adpcmmono, adpcmstereo) play at a fixed 44.1 kHz: they
        // have no Frequency knob. Operation JumpGate starts its 44.1 kHz laser through
        // dcsqxdmono with a rate of 44100, read here as the knob (0x4000 = one
        // sample a frame): the lasers played 2.7 times too fast, far too high.
        // TDORT_OLD_DECODER_RATE=1: rate as for a sampler.
        static const bool old_dec_rate = std::getenv("TDORT_OLD_DECODER_RATE") != nullptr;
        if (!old_dec_rate && (n == "dcsqxdmono" || n == "dcsqxdstereo" || n == "adpcmmono" || n == "adpcmstereo"))
            *fixed = true;
        return Kind::Sampler;
    }
    // ezflix225.dsp is not a sound player: the EZFlix movie library decodes its
    // video with it (see vpp_run). TDORT_NO_VPP=1: the old silent sampler.
    if (has(n, "ezflix") && std::getenv("TDORT_NO_VPP")) { *fixed = true; *half = true; return Kind::Sampler; }
    if (has(n, "envelope")) return Kind::Envelope;
    if (!std::getenv("TDORT_OLD_MATH") && (n == "multiply" || n == "timesplus" || n == "subtract" || n == "add"))
        return Kind::Math;
    if (has(n, "saw") || has(n, "triangle") || has(n, "pulse") || has(n, "square") || has(n, "noise") ||
        has(n, "sine") || has(n, "osc"))
        return Kind::Osc;
    return Kind::Effect;
}

std::vector<std::string> Audio::knob_names(const std::string& tmpl) {
    bool f, h, s; int in;
    switch (classify(tmpl, &f, &h, &s, &in)) {
    case Kind::Sampler: return f ? std::vector<std::string>{"Amplitude"} : std::vector<std::string>{"Frequency", "Amplitude"};
    case Kind::Osc:     return {"Frequency", "Amplitude"};
    case Kind::Math:    return base_name(tmpl) == "timesplus" ? std::vector<std::string>{"InputA", "InputB", "InputC"}
                                                               : std::vector<std::string>{"InputA", "InputB"};
    case Kind::Mixer: {
        std::vector<std::string> k;
        for (int i = 0; i < in; ++i) {
            if (s) { k.push_back("LeftGain" + std::to_string(i)); k.push_back("RightGain" + std::to_string(i)); }
            else k.push_back("Gain" + std::to_string(i));
        }
        return k;
    }
    default: return {};
    }
}

void Audio::Sample::recompute_frames() {
    const uint32_t ch = uint32_t(std::max(1, channels));
    switch (codec) {
    case Codec::Sdx2: frames = bytes / ch; break;
    case Codec::Adp4: frames = bytes * 2 / ch; break;
    default:          frames = bytes / (ch * uint32_t(std::max(1, bits / 8))); break;
    }
}

void Audio::add_instrument(int32_t item, const std::string& tmpl_name) {
    Instrument in;
    in.tmpl = base_name(tmpl_name);
    in.kind = classify(tmpl_name, &in.fixed_rate, &in.half_rate, &in.stereo, &in.inputs);
    // TDORT_AUDIO_LIST=1: name each kind of instrument the game creates and
    // how it is played, once, on stderr (an "effect" is passed through as is).
    if (std::getenv("TDORT_AUDIO_LIST")) {
        static std::set<std::string> listed;
        static const char* kinds[] = {"sample player", "mixer", "output", "oscillator", "envelope", "effect (passed through)", "math", "patch"};
        if (listed.insert(in.tmpl).second) std::fprintf(stderr, "[tdort] audio instrument %s: %s\n", in.tmpl.c_str(), kinds[int(in.kind)]);
    }
    if (in.kind == Kind::Osc && has(in.tmpl, "noise") && !old_dsp_blocks()) console_noise_table();   // made now, not mid-sound
    if (in.kind == Kind::Math)
        in.op = in.tmpl == "timesplus" ? Instrument::Op::TimesPlus : in.tmpl == "subtract" ? Instrument::Op::Sub
              : in.tmpl == "add" ? Instrument::Op::Add : Instrument::Op::Mul;
    // TDORT_EZFLIX_SILENT=1: the old behaviour (EZFlix movie sound muted).
    in.silent = has(base_name(tmpl_name), "ezflix");
    if ((has(in.tmpl, "vpp") || has(in.tmpl, "ezflix")) && !std::getenv("TDORT_NO_VPP")) {
        // The tables vpp4.dsp ships with (its DINI chunk); the loader replaces
        // them with the game's own file when it can read it.
        static const uint16_t uv[16] = {0xF2F2, 0xF2FE, 0xF204, 0xF210, 0xFEF2, 0xFEFE, 0xFE04, 0xFE10,
                                        0x04F2, 0x04FE, 0x0404, 0x0410, 0x10F2, 0x10FE, 0x1004, 0x1010};
        static const uint16_t y[16]  = {0xE8E8, 0xE8FC, 0xE806, 0xE818, 0xFCE8, 0xFCFC, 0xFC06, 0xFC18,
                                        0x06E8, 0x06FC, 0x0606, 0x0618, 0x18E8, 0x18FC, 0x1806, 0x1818};
        in.vpp = true;
        std::copy(uv, uv + 16, in.vpp_tab[0]);
        std::copy(y, y + 16, in.vpp_tab[1]);
    }
    if (in.kind == Kind::Sampler) {
        const std::string& n = in.tmpl;
        if (has(n, "duck")) {             // movie sound: fixed 22050 or 44100 Hz stereo
            in.data_duck = true; in.stereo = true; in.fixed_rate = true; in.half_rate = has(n, "22");
        }
        else if (has(n, "dcsq") || has(n, "sqxd") || has(n, "sdx")) in.data_sdx2 = true;
        if (has(n, "mono") && !in.stereo) in.mono = true;
        else if (has(n, "adpcm")) in.data_adp4 = true;
        // Variable-rate players (adpcmvarmono, varmono8, ...): Frequency 0x8000
        // is the recorded speed. Slam 'n Jam starts its 22 kHz commentary at
        // 0x44D8; read on the 0x4000 scale it played twice too fast.
        if (has(n, "var")) in.freq_unit = 0x8000;
        // sampler.dsp (and samplerenv, sampler3d) too: its Frequency knob's
        // default, 0x8000, is the recorded speed. Shock Wave and Operation
        // JumpGate set it (and AF_TAG_RATE) to 1624-7074 for their 5.5-11 kHz
        // cockpit and effect sounds; on the 0x4000 scale they played twice
        // too fast, thin and high (Shock Wave's cockpit hum peaked near 470 Hz;
        // 55-170 Hz on the console, 55-120 Hz now). TDORT_OLD_SAMPLER_RATE=1:
        // 0x4000, as before.
        else if (n.rfind("sampler", 0) == 0 && !std::getenv("TDORT_OLD_SAMPLER_RATE")) in.freq_unit = 0x8000;
        else if (n.size() >= 2 && n.compare(n.size() - 2, 2, "16") == 0) in.data_bits = 16;
        else if (!n.empty() && n.back() == '8') in.data_bits = 8;
        // sampler.dsp reads 16-bit samples, whatever width the sample was
        // given (varmono8 is the 8-bit player: it keeps a SampleHold and a
        // Toggle to take two samples from each word; sampler.dsp has neither).
        // Bust-A-Move makes its bubble sounds from memory with AF_TAG_WIDTH 1
        // over 16-bit data; read as 8-bit they played as harsh noise, twice
        // as long (6-10 dB too much above 3 kHz in its demo).
        // TDORT_OLD_SAMPLER_WIDTH=1: the sample's own width, as before.
        static const bool old_sampler_width = std::getenv("TDORT_OLD_SAMPLER_WIDTH") != nullptr;
        if (n.rfind("sampler", 0) == 0 && !old_sampler_width) in.data_bits = 16;
        // fixedstereosample, fixedmonosample...: the 16-bit players, named
        // without the width. The instrument reads the data in its own format
        // (stereo for fixedstereosample), whatever the sample says. Slayer
        // streams its 44.1 kHz stereo music into 1-channel sample buffers;
        // read as mono, each 20 KB buffer lasted twice as long, so its music
        // played at half speed and its opening took 3.7 s longer than the
        // console's. TDORT_OLD_SAMPLE_BITS=1: these take the sample's format.
        else if (n.size() >= 6 && n.compare(n.size() - 6, 6, "sample") == 0 && !std::getenv("TDORT_OLD_SAMPLE_BITS"))
            in.data_bits = 16;
    }
    ins_[item] = in;
}

void Audio::add_attachment(int32_t item, const Attachment& a) {
    atts_[item] = a;
    if (Instrument* in = instrument(a.ins)) in->atts.push_back(item);
}

void Audio::remove(int32_t item) {
    static const bool log_chain = std::getenv("TDORT_LOG_CHAIN") != nullptr;
    if (auto it = atts_.find(item); it != atts_.end()) {
        if (log_chain && it->second.active) std::fprintf(stderr, "[audio] attachment %d deleted while playing (pos %.0f)\n", item, it->second.pos);
        // An attachment that has played to its end has ended, even if the
        // mixer has not noticed yet (it does at the next output frame): the
        // linked one starts. Wing Commander III waits for WhereAttachment to
        // reach the end, then detaches it at once; the link was lost with it,
        // the chain of movie sound buffers broke and its movies went silent.
        // TDORT_OLD_DETACH_LINK=1: the linked attachment does not start.
        static const bool old_detach = std::getenv("TDORT_OLD_DETACH_LINK") != nullptr;
        if (!old_detach && it->second.active && it->second.next) {
            const Sample* smp = sample(it->second.sample);
            if (smp && smp->bytes && it->second.pos * attachment_bytes_per_frame(item) >= double(smp->bytes)) {
                if (Instrument* in = instrument(it->second.ins)) attachment_ended(item, it->second, *in);
            }
        }
        if (Instrument* in = instrument(it->second.ins))
            in->atts.erase(std::remove(in->atts.begin(), in->atts.end(), item), in->atts.end());
        for (auto& [id, a] : atts_) if (a.next == item) a.next = 0;
        atts_.erase(it);
        return;
    }
    if (ins_.erase(item)) {
        conns_.erase(std::remove_if(conns_.begin(), conns_.end(),
                                    [&](const Conn& c) { return c.src == item || c.dst == item; }), conns_.end());
        for (auto it = atts_.begin(); it != atts_.end();) it = it->second.ins == item ? atts_.erase(it) : std::next(it);
        return;
    }
    if (samples_.erase(item)) {
        for (auto& [id, a] : atts_) if (a.sample == item) {
            if (log_chain && a.active) std::fprintf(stderr, "[audio] sample %d deleted while attachment %d plays it (pos %.0f)\n", item, id, a.pos);
            a.sample = 0; a.active = false;
        }
        return;
    }
    envelopes_.erase(item);
}

// ---------------------------------------------------------------------------
// control
// ---------------------------------------------------------------------------

int32_t Audio::knob(const Instrument& in, const char* name, int32_t def) const {
    if (auto m = in.mod.find(name); m != in.mod.end()) return m->second;
    auto it = in.knobs.find(name);
    return it == in.knobs.end() ? def : it->second;
}

// A Frequency given by AF_TAG_FREQUENCY, as the player's raw knob value. Each
// instrument file says how a knob's value is converted: the oscillators' from
// hertz, but every sample player's (sampler, samplerenv, varmono8/16,
// adpcmvarmono, ... the same on 26 discs) not at all, so the tag's value goes
// in as it is, like AF_TAG_RATE's. It was doubled for the players that take
// 0x8000 for the recorded speed: Slam 'n Jam's crowd and court sounds (tag
// 0x4000, 0x2000, ...) and Real Pinball's effects (8192) played an octave
// high and thin, up to 11 dB out in the low bands; as it is, both match the
// console to about 0.5 dB. TDORT_OLD_FREQUENCY_DOUBLED=1: doubled.
int32_t Audio::documented_frequency(const Instrument& in, int32_t v) {
    static const bool doubled = std::getenv("TDORT_OLD_FREQUENCY_DOUBLED") != nullptr;
    if (!doubled || in.kind != Kind::Sampler || in.freq_unit != 0x8000) return v;
    return int32_t(std::min<int64_t>(int64_t(v) * 2, 0x7FFFFFFF));
}

// A knob keeps to the range its instrument's file gives it: 0 to 0x7FFF for a
// mixer's gains and for every system player's Amplitude (the same on 38 discs).
// Space Hulk sets its effects' mixer gains to 0x3FC00, which the console takes
// as full level; as it was, they played eight times as loud, badly distorted.
// TDORT_OLD_KNOB_RANGE=1: any value.
static int32_t knob_range(const Audio::Instrument& in, const std::string& k, int32_t value) {
    static const bool old = std::getenv("TDORT_OLD_KNOB_RANGE") != nullptr;
    if (old || in.kind == Audio::Kind::Patch || in.kind == Audio::Kind::Effect) return value;
    if (k == "Amplitude" || (in.kind == Audio::Kind::Mixer && has(k, "Gain"))) return std::clamp(value, 0, 0x7FFF);
    return value;
}

void Audio::set_knob(int32_t ins, const std::string& k, int32_t value) {
    if (Instrument* in = instrument(ins)) {
        in->knobs[k] = knob_range(*in, k, value);
        knobs_changed(*in);
        if (in->kind == Kind::Envelope && (k == "Env.request" || k == "Request")) in->env_game = true;
        if (k == "Frequency" || k == "Rate") in->pitch_step = -1;   // an explicit rate overrides note tags
    }
}

int32_t Audio::knob_now(int32_t ins, const std::string& k) {
    const Instrument* in = instrument(ins);
    if (!in) return 0;
    if (auto it = in->knobs.find(k); it != in->knobs.end()) return it->second;
    return k == "Amplitude" ? 0x7FFF : k == "Frequency" ? 0x8000 : 0;
}

static void reset_play(Audio::Attachment& a) {
    a.active = true; a.released = false;
    a.pos = a.start_at;
    a.dec_frame = int64_t(a.start_at) - 1;
    a.dec_val[0] = a.dec_val[1] = 0;
    a.dec_prev[0] = a.dec_prev[1] = 0;
    a.adp_index[0] = a.adp_index[1] = 0;
    a.env_ms = 0;
}

void Audio::start(int32_t id, int32_t amplitude, int32_t rate, int32_t pitch, int32_t velocity, uint32_t freq16) {
    Instrument* in = instrument(id);
    if (!in) return;
    in->st = Instrument::St::Started;
    in->paused = false;
    in->env_game = false; in->env_seg = -1;   // the envelope sets the level again from its first point
    in->phase = 0;
    if (in->kind == Kind::Patch && in->patch && !old_dsp_blocks()) {
        // Starting an instrument does not clear the DSP's working memory: on
        // the console a filter that is still ringing keeps ringing (the probe
        // stops and starts its filter and the ring carries on). Shock Wave
        // fires every shot through the same PlayerShot instrument, so its
        // undamped filter rings up over the shots to nearly full level; with
        // the state cleared on each start the shots were a quarter as loud.
        // Envelopes do start again from their first point.
        for (size_t b = 0; b < in->patch->blocks.size() && b * 4 + 3 < in->pst.size(); ++b)
            if (in->patch->blocks[b].type == Patch::Type::Envelope) in->pst[b * 4 + 1] = 0.0;
    } else if (in->kind == Kind::Patch) std::fill(in->pst.begin(), in->pst.end(), 0.0);   // envelopes from the start
    knobs_changed(*in);
    if (amplitude >= 0) in->knobs["Amplitude"] = knob_range(*in, "Amplitude", amplitude);
    else if (velocity >= 0) in->knobs["Amplitude"] = std::min(0x7FFF, velocity * 0x7FFF / 127);
    // AF_TAG_RATE sets the player's Frequency knob as it is, and so does
    // AF_TAG_FREQUENCY for a sample player (see documented_frequency).
    if (rate >= 0) { in->knobs["Frequency"] = rate; in->pitch_step = -1; }
    else if (freq16) { in->knobs["Frequency"] = documented_frequency(*in, int32_t(freq16)); in->pitch_step = -1; freq16 = 0; }

    // Auto-start attachments: per FIFO, the first one not marked NOAUTOSTART.
    std::map<std::string, bool> fifo_started;
    for (int32_t aid : in->atts) {
        Attachment& a = atts_[aid];
        a.active = false;
        if (a.envelope) { reset_play(a); continue; }
        if ((a.flags & 1) || fifo_started[a.fifo]) continue;
        fifo_started[a.fifo] = true;
        reset_play(a);
    }

    // A note (pitch / frequency) sets the rate relative to the sample's own.
    if ((pitch >= 0 || freq16) && in->kind == Kind::Sampler && !in->fixed_rate) {
        const Sample* s = nullptr;
        for (int32_t aid : in->atts) if ((s = sample(atts_[aid].sample))) break;
        const double srate = s ? s->rate : 22050.0;
        const int base = s ? s->base_note : 60;
        const double det = s ? s->detune / 1200.0 : 0.0;
        double ratio;
        if (pitch >= 0) ratio = std::pow(2.0, (pitch - base) / 12.0 - det);
        else ratio = (freq16 / 65536.0) / (440.0 * std::pow(2.0, (base - 69) / 12.0));
        in->pitch_step = ratio * srate / kRate;
    }
    if (trace) std::fprintf(stderr, "[audio] start %d (%s)\n", id, in->tmpl.c_str());
}

void Audio::release(int32_t id) {
    Instrument* in = instrument(id);
    if (!in || in->st == Instrument::St::Stopped) return;
    in->st = Instrument::St::Released;
    for (int32_t aid : in->atts) atts_[aid].released = true;
}

void Audio::stop(int32_t id) {
    Instrument* in = instrument(id);
    if (!in) return;
    in->st = Instrument::St::Stopped;
    for (int32_t aid : in->atts) atts_[aid].active = false;
}

void Audio::start_attachment(int32_t id) {
    Attachment* a = attachment(id);
    if (!a) return;
    if (Instrument* in = instrument(a->ins))   // one sample per FIFO at a time
        for (int32_t o : in->atts) if (o != id && atts_[o].fifo == a->fifo && !a->envelope) atts_[o].active = false;
    reset_play(*a);
}

void Audio::release_attachment(int32_t id) { if (Attachment* a = attachment(id)) a->released = true; }
void Audio::stop_attachment(int32_t id)    { if (Attachment* a = attachment(id)) a->active = false; }

void Audio::connect(int32_t src, const std::string& sp, int32_t dst, const std::string& dp) {
    disconnect(src, sp, dst, dp);
    // An input reads one source: connecting another replaces the first. Flopon
    // World connects its player's left output and then the right to the same
    // mixer input; both were added up, 4 to 6 dB too loud.
    // TDORT_OLD_CONNECT_ADD=1: they add up.
    static const bool old = std::getenv("TDORT_OLD_CONNECT_ADD") != nullptr;
    if (!old) conns_.erase(std::remove_if(conns_.begin(), conns_.end(), [&](const Conn& c) { return c.dst == dst && c.dst_port == dp; }), conns_.end());
    conns_.push_back({src, sp, dst, dp});
}

void Audio::disconnect(int32_t src, const std::string& sp, int32_t dst, const std::string& dp) {
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(), [&](const Conn& c) {
        return c.src == src && c.dst == dst && c.src_port == sp && c.dst_port == dp; }), conns_.end());
}

int Audio::status(int32_t item) const {
    if (auto it = ins_.find(item); it != ins_.end())
        return it->second.st == Instrument::St::Started ? 3 : it->second.st == Instrument::St::Released ? 2 : 1;
    if (auto it = atts_.find(item); it != atts_.end())
        return !it->second.active ? 1 : it->second.released ? 2 : 3;
    return 0;
}

// ---------------------------------------------------------------------------
// sample decoding
// ---------------------------------------------------------------------------

static const int kImaStep[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};
static const int kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int32_t Audio::decode(Attachment& a, const Sample& s, int64_t frame, int ch) {
    const auto& ram = mem_.ram;
    const int chs = std::max(1, s.channels);
    auto rd8 = [&](uint64_t addr) -> int32_t { return addr < kRamEnd ? int32_t(int8_t(ram[size_t(addr)])) : 0; };
    if (s.codec == Codec::Pcm) {
        if (s.bits <= 8) return rd8(s.addr + uint64_t(frame) * chs + ch) * 256;
        const uint64_t at = s.addr + (uint64_t(frame) * chs + ch) * 2;
        return at + 1 < kRamEnd ? int32_t(int16_t(uint16_t(ram[size_t(at)] << 8 | ram[size_t(at + 1)]))) : 0;
    }
    // Compressed: decode sequentially; a jump backwards (loop) restarts there
    // from the current values, which is what a streaming decoder does anyway.
    // The frame just decoded is asked for again for its second channel: answer
    // from the decoder state. Only an earlier frame (a loop) means decoding again.
    if (frame == a.dec_frame) return a.dec_val[std::min(ch, 1)];
    if (frame < a.dec_frame) { a.dec_frame = frame - 1; a.duck_left = 0; a.duck_skip = 0; }
    if (frame - a.dec_frame > 1 << 20) a.dec_frame = frame - 1;   // never spin on a wild position
    while (a.dec_frame < frame) {
        ++a.dec_frame;
        a.dec_prev[0] = a.dec_val[0]; a.dec_prev[1] = a.dec_val[1];
        if (s.codec == Codec::Duck) {
            const uint64_t at = s.addr + uint64_t(a.dec_frame);
            const uint8_t b0 = at < kRamEnd ? ram[size_t(at)] : 0, b1 = at + 1 < kRamEnd ? ram[size_t(at + 1)] : 0;
            if (a.duck_skip > 0) { --a.duck_skip; continue; }          // rest of a block header: hold the sample
            if (a.duck_left <= 0 && b0 == 0xF7 && b1 == 0x7F) {         // block header: new step indexes
                a.adp_index[0] = std::min<int>(88, at + 2 < kRamEnd ? ram[size_t(at + 2)] : 0);
                a.adp_index[1] = std::min<int>(88, at + 3 < kRamEnd ? ram[size_t(at + 3)] : 0);
                a.duck_left = 1508; a.duck_skip = 3;
                continue;
            }
            if (a.duck_left > 0) --a.duck_left;
            for (int c = 0; c < 2; ++c) {
                const int code = c == 0 ? (b0 >> 4) : (b0 & 15);
                const int step = kImaStep[a.adp_index[c]];
                int diff = step >> 3;
                if (code & 4) diff += step;
                if (code & 2) diff += step >> 1;
                if (code & 1) diff += step >> 2;
                a.dec_val[c] = std::clamp(a.dec_val[c] + ((code & 8) ? -diff : diff), -32768, 32767);
                a.adp_index[c] = std::clamp(a.adp_index[c] + kImaIndex[code], 0, 88);
            }
            continue;
        }
        for (int c = 0; c < chs && c < 2; ++c) {
            if (s.codec == Codec::Sdx2) {
                const int32_t b = rd8(s.addr + uint64_t(a.dec_frame) * chs + c);
                const int32_t sq = (b * b * 2) * (b < 0 ? -1 : 1);
                int32_t v = (b & 1) ? a.dec_val[c] + sq : sq;
                a.dec_val[c] = std::clamp(v, -32768, 32767);
            } else {   // ADP4: IMA ADPCM, high nibble first
                const uint64_t nib = uint64_t(a.dec_frame) * chs + c;
                const uint64_t addr = s.addr + nib / 2;
                const uint8_t byte = addr < kRamEnd ? ram[size_t(addr)] : 0;
                static const bool low_first = std::getenv("TDORT_ADP_LOWFIRST") != nullptr;
                const bool second = (nib & 1) != 0;
                const int code = (second != low_first) ? (byte & 15) : (byte >> 4);
                const int step = kImaStep[a.adp_index[c]];
                int diff = step >> 3;
                if (code & 4) diff += step;
                if (code & 2) diff += step >> 1;
                if (code & 1) diff += step >> 2;
                int32_t v = a.dec_val[c] + ((code & 8) ? -diff : diff);
                a.dec_val[c] = std::clamp(v, -32768, 32767);
                a.adp_index[c] = std::clamp(a.adp_index[c] + kImaIndex[code], 0, 88);
            }
        }
    }
    return a.dec_val[std::min(ch, 1)];
}

void Audio::set_vpp_tables(int32_t ins, const uint16_t* uv, const uint16_t* y) {
    if (Instrument* in = instrument(ins)) {
        std::copy(uv, uv + 16, in->vpp_tab[0]);
        std::copy(y, y + 16, in->vpp_tab[1]);
    }
}

// vpp4.dsp: translate every started InFIFO/OutFIFO pair at once, then end
// those attachments so the cue the player waits on (end of InFIFO1) fires.
void Audio::vpp_run(Instrument& in) {
    if (in.st == Instrument::St::Stopped || in.paused) return;
    std::vector<int32_t> done;
    // ezflix225.dsp loads its tables from InFIFO0 first: 16 pairs of
    // (YQuantVals[i], UVQuantVals[i]).
    for (int32_t aid : in.atts) {
        auto it = atts_.find(aid);
        if (it == atts_.end() || !it->second.active || it->second.fifo != "InFIFO0") continue;
        if (const Sample* t = sample(it->second.sample); t && t->addr && t->bytes >= 64 && uint64_t(t->addr) + 64 <= kRamEnd)
            for (int i = 0; i < 16; ++i) {
                const uint32_t at = t->addr + uint32_t(i) * 4;
                in.vpp_tab[1][i] = uint16_t(mem_.ram[at] << 8 | mem_.ram[at + 1]);
                in.vpp_tab[0][i] = uint16_t(mem_.ram[at + 2] << 8 | mem_.ram[at + 3]);
            }
        done.push_back(aid);
    }
    for (int k = 1; k <= 3; ++k) {
        int32_t ia = 0, oa = 0;
        for (int32_t aid : in.atts) {
            auto it = atts_.find(aid);
            if (it == atts_.end() || !it->second.active) continue;
            if (it->second.fifo == "InFIFO" + std::to_string(k)) ia = aid;
            else if (it->second.fifo == "OutFIFO" + std::to_string(k)) oa = aid;
        }
        if (!ia || !oa) continue;
        const Sample* si = sample(atts_[ia].sample);
        const Sample* so = sample(atts_[oa].sample);
        if (si && so && si->addr && so->addr) {
            const uint16_t* tab = in.vpp_tab[k == 3 ? 0 : 1];
            const uint32_t words = std::min(si->bytes / 2, so->bytes / 8);
            std::vector<uint8_t> out(size_t(words) * 8);
            for (uint32_t i = 0; i < words; ++i) {
                const uint64_t at = uint64_t(si->addr) + i * 2;
                const uint16_t w = at + 1 < kRamEnd ? uint16_t(mem_.ram[size_t(at)] << 8 | mem_.ram[size_t(at + 1)]) : 0;
                for (int j = 0; j < 4; ++j) {
                    const uint16_t v = tab[(w >> (12 - 4 * j)) & 15];
                    out[i * 8 + j * 2] = uint8_t(v >> 8);
                    out[i * 8 + j * 2 + 1] = uint8_t(v);
                }
            }
            if (!out.empty() && uint64_t(so->addr) + out.size() <= kRamEnd) mem_.write_block(so->addr, out.data(), uint32_t(out.size()));
            if (trace) std::fprintf(stderr, "[audio] vpp fifo %d: %u words %08X -> %08X\n", k, words, si->addr, so->addr);
        }
        done.push_back(ia);
        done.push_back(oa);
    }
    for (int32_t aid : done) attachment_ended(aid, atts_[aid], in);
}

void Audio::attachment_ended(int32_t id, Attachment& a, Instrument& in) {
    if (trace && in.data_duck) std::fprintf(stderr, "[audio] movie attachment %d ended at %.0f\n", id, a.pos);
    static const bool log_chain = std::getenv("TDORT_LOG_CHAIN") != nullptr;
    if ((trace || log_chain) && !a.next && in.kind == Kind::Sampler) std::fprintf(stderr, "[audio] attachment %d ended with nothing linked after it\n", id);
    a.active = false;
    if (a.cue && a.cue_at == -2 && on_cue) { ++cues_fired; on_cue(a.cue); }
    if (a.next) if (Attachment* n = attachment(a.next)) {
        const double carry = 0;
        reset_play(*n);
        n->pos += carry;
        // The DSP's decoder keeps its state in the instrument, not in the
        // sample: a delta-coded stream (SDX2, ADPCM) carries on from the last
        // value into the linked buffer. Starting each buffer from zero put a
        // step at every buffer change, heard as pops and crackle (Need for
        // Speed's movie and menu music). TDORT_OLD_STREAM_DECODE=1: reset.
        static const bool old_dec = std::getenv("TDORT_OLD_STREAM_DECODE") != nullptr;
        if (!old_dec && n->ins == a.ins) {
            n->dec_val[0] = a.dec_val[0]; n->dec_val[1] = a.dec_val[1];
            n->dec_prev[0] = a.dec_val[0]; n->dec_prev[1] = a.dec_val[1];
            n->adp_index[0] = a.adp_index[0]; n->adp_index[1] = a.adp_index[1];
        }
    }
    if (a.flags & 2) stop(a.ins);
    (void)id; (void)in;
}

// adpcmst2.dsp and adpcmstereo.dsp decode two mono ADPCM streams, one per
// side: InFIFO0 feeds the left output and InFIFO1 the right, each with its own
// decoder state (the files name InFIFO0/InFIFO1 and keep L and R state apart).
// Real Doom plays its level music through adpcmst2 as two chains of buffers,
// one per FIFO. Read as one mono player, both streams were added and sent to
// both speakers: the music was dead centre and 3 dB louder than on the
// console. TDORT_OLD_ADPCM_FIFOS=1: one player, as before.
static bool two_fifo_player(const Audio::Instrument& in) {
    static const bool old = std::getenv("TDORT_OLD_ADPCM_FIFOS") != nullptr;
    return !old && in.data_adp4 && (in.tmpl == "adpcmst2" || in.tmpl == "adpcmstereo");
}

// One output frame from one attachment. Returns false when nothing played.
bool Audio::sampler_frame(Instrument& in, Attachment& a, float& l, float& r) {
    const Sample* orig = sample(a.sample);
    if (!orig) return false;
    // A sample with no sound (no address or no length, as a streaming
    // player's buffer between fills) plays nothing and its attachment ends at
    // once, firing its cue and starting the linked one, as on the DSP. Waiting
    // here stalled Twisted's opening stream.
    if (!orig->addr || !orig->bytes) { if (!std::getenv("TDORT_OLD_EMPTY")) a.ended_flag = true; return false; }
    Sample eff;
    const Sample* s = orig;
    if (in.data_bits || in.data_sdx2 || in.data_adp4 || in.data_duck) {   // the instrument decides the format
        eff = *orig;
        if (in.data_duck) { eff.codec = Codec::Duck; eff.channels = 2; eff.frames = eff.bytes; }
        else if (in.data_sdx2) eff.codec = Codec::Sdx2;
        else if (in.data_adp4) eff.codec = Codec::Adp4;
        else { eff.codec = Codec::Pcm; eff.bits = in.data_bits; }
        if (two_fifo_player(in)) eff.channels = 1;   // one side per FIFO
        else if (in.stereo || (in.data_adp4 && std::getenv("TDORT_ADP_STEREO"))) eff.channels = 2;
        // A mono player reads one channel, whatever the sample says: Alone in
        // the Dark streams its narration into buffers it declares stereo and
        // plays them with dcsqxdmono; read as stereo, two bytes went by per
        // frame and the voice was twice too fast and high (chipmunk), with
        // 60 fps on or off. TDORT_OLD_MONO_DATA=1: the sample's channels.
        else if (in.mono && !std::getenv("TDORT_OLD_MONO_DATA")) eff.channels = 1;
        if (!in.data_duck) eff.recompute_frames();
        // Bytes per frame as the sample declares it (its width and channels,
        // over its compression ratio) and as this instrument reads the data.
        // A compressed sample is 16 bits before compression. The ratio left
        // out, an SDX2 file's loop points came out twice as far on, past its
        // end, and the loop was dropped: Yamada Kamachi Bijutsukan's music
        // played once and stopped. TDORT_OLD_LOOP_RATIO=1: left out.
        static const bool old_ratio = std::getenv("TDORT_OLD_LOOP_RATIO") != nullptr;
        const double decl_bpf = orig->ratio > 1 && !old_ratio
            ? 2.0 * std::max(1, orig->channels) / orig->ratio
            : double(std::max(1, orig->bits / 8) * std::max(1, orig->channels));
        double eff_bpf;
        switch (eff.codec) {
        case Codec::Duck: eff_bpf = 1.0; break;
        case Codec::Sdx2: eff_bpf = double(std::max(1, eff.channels)); break;
        case Codec::Adp4: eff_bpf = 0.5 * std::max(1, eff.channels); break;
        default:          eff_bpf = double(std::max(1, eff.bits / 8) * std::max(1, eff.channels)); break;
        }
        if (decl_bpf != eff_bpf) {
            // Loop points were given in the sample's own frames (the folio turns
            // them into byte addresses with the sample's width); when the
            // instrument reads the data in another format, rescale them so they
            // land on the same bytes. Without this a streaming ring loops at its
            // middle: Slam 'n Jam's movie sound and Madden's intro music, which
            // then played twice, a moment apart.
            const double k = decl_bpf / eff_bpf;
            auto sc = [&](int64_t v) { return v < 0 ? v : int64_t(double(v) * k + 0.5); };
            eff.sus_begin = sc(eff.sus_begin); eff.sus_end = sc(eff.sus_end);
            eff.rel_begin = sc(eff.rel_begin); eff.rel_end = sc(eff.rel_end);
            // A loop to the end of an odd number of bytes comes out one frame
            // past it: Paddock Note '95's race music (183913 bytes, played as
            // 16-bit) lost its loop and stopped. TDORT_OLD_LOOP_END=1: lost.
            static const bool old_end = std::getenv("TDORT_OLD_LOOP_END") != nullptr;
            if (!old_end) {
                if (eff.sus_end == int64_t(eff.frames) + 1) eff.sus_end = eff.frames;
                if (eff.rel_end == int64_t(eff.frames) + 1) eff.rel_end = eff.frames;
            }
        }
        if (eff.sus_end > int64_t(eff.frames)) eff.sus_end = -1;
        if (eff.rel_end > int64_t(eff.frames)) eff.rel_end = -1;
        s = &eff;
    }
    if (!s->frames) { if (!std::getenv("TDORT_OLD_EMPTY")) a.ended_flag = true; return false; }
    double step;
    if (in.fixed_rate) step = in.half_rate ? 0.5 : 1.0;
    else if (in.pitch_step >= 0) step = in.pitch_step;
    else {
        // Frequency knob: freq_unit (0x4000, or 0x8000 for sampler.dsp and
        // the variable-rate players) = one sample per 44.1 kHz frame.
        if (in.c_freq_ver != in.kver) { in.c_freq = knob(in, "Frequency", knob(in, "Rate", in.freq_unit)); in.c_freq_ver = in.kver; }
        step = std::max(0, in.c_freq) / double(in.freq_unit);
    }
    step *= in.bend;

    // Loops: sustain while held, release loop after release.
    const bool held = !a.released && in.st == Instrument::St::Started;
    const int64_t lb = held ? s->sus_begin : s->rel_begin, le = held ? s->sus_end : s->rel_end;
    if (lb >= 0 && le > lb && le <= int64_t(s->frames) && a.pos >= double(le)) {
        a.pos -= double(le - lb);
        if (a.cue && a.cue_at == -1 && on_cue) on_cue(a.cue);
    }
    if (a.pos >= double(s->frames)) { a.ended_flag = true; return false; }

    const int64_t f = int64_t(a.pos);
    const int chs = std::max(1, s->channels);
    static const bool old_codec_steps = std::getenv("TDORT_OLD_CODEC_STEPS") != nullptr;
    // (Interpolated compressed samples decode f + 1 only: asking for f after
    // it would make the decoder start again.)
    const bool codec_lerp = s->codec != Codec::Pcm && !old_codec_steps && step < 1.0 && f + 1 < int64_t(s->frames);
    float v0 = codec_lerp ? 0.0f : decode(a, *s, f, 0) / 32768.0f;
    float v1 = codec_lerp ? 0.0f : chs > 1 ? decode(a, *s, f, 1) / 32768.0f : v0;
    if (s->codec == Codec::Pcm && f + 1 < int64_t(s->frames)) {   // linear interpolation
        const float t = float(a.pos - double(f));
        v0 += (decode(a, *s, f + 1, 0) / 32768.0f - v0) * t;
        if (chs > 1) v1 += (decode(a, *s, f + 1, 1) / 32768.0f - v1) * t; else v1 = v0;
    } else if (codec_lerp) {
        // Compressed samples played slower than one a frame (Shock Wave's
        // 22 kHz voices in its films and briefings, SDX2) are interpolated
        // too, as the console's sample players do; held as steps, each
        // sample's edge was heard as crackle and the voices sounded harsh
        // (2-3 times the console's energy above 8 kHz). The decoder runs
        // ahead one frame and keeps the one before. TDORT_OLD_CODEC_STEPS=1:
        // steps, as before.
        const float t = float(a.pos - double(f));
        const float n0 = decode(a, *s, f + 1, 0) / 32768.0f, n1 = chs > 1 ? decode(a, *s, f + 1, 1) / 32768.0f : n0;
        const float p0 = a.dec_prev[0] / 32768.0f, p1 = chs > 1 ? a.dec_prev[1] / 32768.0f : p0;
        v0 = p0 + (n0 - p0) * t;
        v1 = chs > 1 ? p1 + (n1 - p1) * t : v0;
    }
    if (two_fifo_player(in)) { if (a.fifo == "InFIFO1") r += v0; else l += v0; }
    else { l += v0; r += v1; }

    const double old = a.pos;
    a.pos += step;
    if (a.cue && a.cue_at >= 0 && old < a.cue_at && a.pos >= a.cue_at && on_cue) on_cue(a.cue);
    return true;
}

float Audio::envelope_gain(Instrument& in) {
    float g = 1.0f;
    for (int32_t aid : in.atts) {
        Attachment& a = atts_[aid];
        if (!a.envelope || !a.active) continue;
        auto it = envelopes_.find(a.envelope);
        if (it == envelopes_.end() || it->second.points.empty()) continue;
        const Envelope& e = it->second;
        const bool held = !a.released && in.st == Instrument::St::Started;
        double t = a.env_ms;
        if (held && e.sus_end >= 0 && e.sus_end < int(e.points.size()) && t > e.points[size_t(e.sus_end)].second)
            t = e.points[size_t(e.sus_end)].second;           // hold at the sustain point
        else if (!held && e.sus_end >= 0 && e.sus_end < int(e.points.size()) && t < e.points[size_t(e.sus_end)].second)
            a.env_ms = t = e.points[size_t(e.sus_end)].second; // released: continue from it
        float v = float(e.points.back().first);
        int seg = int(e.points.size());
        for (size_t i = 0; i + 1 < e.points.size(); ++i) {
            const auto& p0 = e.points[i]; const auto& p1 = e.points[i + 1];
            if (t >= p0.second && t <= p1.second) {
                seg = int(i);
                const double span = std::max(1, p1.second - p0.second);
                v = float(p0.first + (p1.first - p0.first) * (t - p0.second) / span);
                break;
            }
        }
        if (t < e.points.front().second) { v = float(e.points.front().first); seg = -2; }
        if (in.kind == Kind::Envelope) in.env_seg = seg;
        g *= std::clamp(v / 32767.0f, 0.0f, 1.0f);
        a.env_ms += 1000.0 / kRate;
        // Past the last point and not holding at a sustain point: the
        // envelope has finished, which ends its attachment (and fires a
        // CUE_AT_END cue; Creature Shock waits for one after its intro).
        const bool holding = held && e.sus_end >= 0 && e.sus_end < int(e.points.size());
        if (!holding && t >= e.points.back().second) attachment_ended(aid, a, in);
    }
    envelope_gain_value_ = g * 32767.0;
    return g;
}

bool Audio::has_active_envelope(const Instrument& in) const {
    for (int32_t aid : in.atts) {
        auto it = atts_.find(aid);
        if (it != atts_.end() && it->second.envelope && it->second.active) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// mixing
// ---------------------------------------------------------------------------

static int port_index(const std::string& port) {
    size_t i = port.size();
    while (i > 0 && std::isdigit(uint8_t(port[i - 1]))) --i;
    return i < port.size() ? std::atoi(port.c_str() + i) : 0;
}

void Audio::prep_conn(const Conn& c) {
    c.dst_input = has(c.dst_port, "Input");
    c.src_side = has(c.src_port, "Left") ? 1 : has(c.src_port, "Right") ? 2 : 0;
    c.dst_side = has(c.dst_port, "Left") ? 1 : has(c.dst_port, "Right") ? 2 : 0;
    c.math_k = c.dst_port == "InputA" ? 0 : c.dst_port == "InputB" ? 1 : c.dst_port == "InputC" ? 2 : -1;
    const std::string n = std::to_string(port_index(c.dst_port));
    c.g = "Gain" + n; c.lg = "LeftGain" + n; c.rg = "RightGain" + n;
    c.gver = ~0ull;
    c.prepped = true;
}

void Audio::eval(int32_t id, Instrument& in) {
    if (in.stamp == stamp_) return;
    if (in.busy) return;                 // feedback loop: use last frame's value
    in.busy = true;
    float l = 0, r = 0;
    const bool running = in.st != Instrument::St::Stopped && !in.paused;

    // Connections into a knob (any port that isn't an "Input"): the source's
    // output drives that knob. Games wire envelope.dsp into a mixer's gain
    // knobs to fade sound in and out (Real Pinball's movie player does).
    for (const Conn& c : conns_) {
        if (c.dst != id) continue;
        if (!c.prepped) prep_conn(c);
        if (c.dst_input) continue;
        auto it = ins_.find(c.src);
        if (it == ins_.end()) continue;
        eval(c.src, it->second);
        const int32_t v = int32_t(std::clamp(it->second.out_l * 32767.0f, -32768.0f, 32767.0f));
        auto m = in.mod.find(c.dst_port);
        if (m == in.mod.end()) { in.mod.emplace(c.dst_port, v); knobs_changed(in); }
        else if (m->second != v) { m->second = v; knobs_changed(in); }
    }
    // A duck movie player (adpcmduck22S.dsp) is loaded through its knobs
    // while it runs: PlayControl 0x8000 + n writes InitValue into its table n,
    // and only PlayControl 1 plays. Gex loads the next film's player that way
    // over the last film's buffer; played meanwhile, the end of the Crystal
    // Dynamics film went on after its picture for 2.5 s where the console is
    // silent. A player never given PlayControl plays as before.
    // TDORT_OLD_DUCK_CONTROL=1: played whatever PlayControl says.
    static const bool old_duck_control = std::getenv("TDORT_OLD_DUCK_CONTROL") != nullptr;
    const bool duck_held = in.data_duck && !old_duck_control && in.knobs.count("PlayControl") &&
                           knob(in, "PlayControl", 1) != 1;
    switch (in.kind) {
    case Kind::Sampler:
        if (running && in.start_wait > 0) { --in.start_wait; break; }
        if (running && !duck_held) {
            // A buffer that ends hands over to the one linked after it within
            // the same output frame, as the DSP does. Leaving that frame empty
            // put one silent sample at every buffer change of a stream (a
            // click: Killing Time's and Pebble Beach's music). Playing the
            // linked attachment right away; TDORT_OLD_LINK_GAP=1: the gap.
            static const bool old_gap = std::getenv("TDORT_OLD_LINK_GAP") != nullptr;
            int32_t handed = 0;
            for (size_t k = 0; k < in.atts.size(); ++k) {
                const int32_t aid = in.atts[k];
                if (aid == handed) continue;            // already played this frame
                Attachment& a = atts_[aid];
                if (!a.active || a.envelope) continue;
                if (!sampler_frame(in, a, l, r) && a.ended_flag) {
                    a.ended_flag = false;
                    const int32_t next = a.next;
                    attachment_ended(aid, a, in);
                    if (!old_gap && next && next != aid) {
                        Attachment* n = attachment(next);
                        if (n && n->active && !n->envelope && n->ins == a.ins) {
                            sampler_frame(in, *n, l, r);
                            handed = next;
                        }
                    }
                }
            }
            if (in.c_amp_ver != in.kver) { in.c_amp = knob(in, "Amplitude", 0x7FFF); in.c_amp_ver = in.kver; }
            const float amp = in.silent ? 0.0f : std::clamp(in.c_amp, 0, 0x7FFF) / 32767.0f * envelope_gain(in);
            l *= amp; r *= amp;
            if (in.data_duck) {
                // Half level: Gex's opening films (adpcmduck22S.dsp) played a
                // steady 6.0 dB above the console in every band from 40 Hz to
                // 6 kHz, with the pictures in step. TDORT_OLD_DUCK_LEVEL=1:
                // full level, as before.
                static const bool old_duck_level = std::getenv("TDORT_OLD_DUCK_LEVEL") != nullptr;
                if (!old_duck_level) { l *= in.duck_level; r *= in.duck_level; }
                // Movie sound never resets its sample values, so any seam in the
                // streamed data (playback briefly out of step with the movie
                // player) leaves a lasting offset. A one-pole high-pass (about
                // 7 Hz, inaudible) removes the drift.
                constexpr float kPole = 0.999f;
                float* io[2] = {&l, &r};
                for (int c = 0; c < 2; ++c) {
                    const float x = *io[c];
                    const float y = x - in.dc_in[c] + kPole * in.dc_out[c];
                    in.dc_in[c] = x; in.dc_out[c] = y; *io[c] = y;
                }
            }
        }
        break;
    case Kind::Osc:
        if (running) {
            int fk = std::max(0, knob(in, "Frequency", 0x0800));
            if (in.tmpl == "sawtooth" && !old_dsp_blocks()) fk = std::min(fk, 0x2000);   // its top (see old_dsp_blocks)
            const double hz = fk * double(kRate) / 65536.0;
            in.phase += hz / kRate;
            in.phase -= std::floor(in.phase);
            float v;
            if (in.wave < 0) {
                const std::string& n = in.tmpl;
                in.wave = has(n, "noise") ? 1 : has(n, "tri") ? 2 : (has(n, "pulse") || has(n, "square")) ? 3 : has(n, "sine") ? 4 : 0;
            }
            if (in.wave == 1 && !old_dsp_blocks()) v = console_noise(0x12345678u, in.noise++);   // in.noise: sample count
            else if (in.wave == 1) { in.noise = in.noise * 1664525u + 1013904223u; v = int32_t(in.noise) / 2147483648.0f; }
            else if (in.wave == 2) v = float(in.phase < 0.5 ? in.phase * 4 - 1 : 3 - in.phase * 4);
            else if (in.wave == 3) v = in.phase < 0.5 ? 1.0f : -1.0f;
            else if (in.wave == 4) v = float(std::sin(in.phase * 6.283185307179586));
            else v = float(in.phase * 2 - 1);
            v *= std::clamp(knob(in, "Amplitude", 0x7FFF), 0, 0x7FFF) / 32767.0f * envelope_gain(in);
            l = r = v;
        }
        break;
    case Kind::Envelope:
        // envelope.dsp with an envelope attached: the output follows the
        // envelope over time. Otherwise the level moves toward Env.request
        // by Env.incr per frame (0 = at once); the output is that level.
        // The audio folio plays an attached envelope by setting the
        // instrument's Env.request (and Env.incr) at each of its points; a
        // value the game sets itself holds until the next point. Lucienne's
        // Quest fades its music in with an envelope that stops at 16384
        // (its sustain point), then raises Env.request to 24576 itself; held
        // at the envelope's level, the music played 3.5 dB below the console.
        // TDORT_OLD_ENV_REQUEST=1: the envelope's level, whatever the game sets.
        static const bool old_env_request = std::getenv("TDORT_OLD_ENV_REQUEST") != nullptr;
        if (running && has_active_envelope(in) && (!in.env_game || old_env_request)) {
            in.env = envelope_gain(in) * 32767.0;
            l = r = float(in.env / 32767.0);
        } else if (running && has_active_envelope(in)) {
            const int seg = in.env_seg;
            const double from = in.env;
            envelope_gain(in);                     // its time goes on
            if (in.env_seg != seg) { in.env_game = false; in.env = envelope_gain_value_; }
            else {
                const double target = knob(in, "Env.request", knob(in, "Request", 0x7FFF));
                const double incr = std::max(0, knob(in, "Env.incr", knob(in, "Incr", 0)));
                in.env = (incr <= 0 || std::fabs(target - from) <= incr) ? target : from + (target > from ? incr : -incr);
            }
            l = r = float(in.env / 32767.0);
        } else if (running) {
            const double target = knob(in, "Env.request", knob(in, "Request", 0x7FFF));
            const double incr = std::max(0, knob(in, "Env.incr", knob(in, "Incr", 0)));
            if (incr <= 0 || std::fabs(target - in.env) <= incr) in.env = target;
            else in.env += target > in.env ? incr : -incr;
            l = r = float(in.env / 32767.0);
        }
        break;
    case Kind::Patch:
        if (running) l = r = patch_run(in);
        break;
    case Kind::Math: {
        // A 4-quadrant fixed-point unit: each operand is the output of the
        // instrument connected to that knob, or the knob's own value (signed,
        // $7FFF = 1.0). multiply.dsp is a ring modulator (Output = A*B); Need
        // for Speed scales each engine voice by a level this way. Summing the
        // inputs instead played the voices unscaled and clipped into static.
        float v[3][2];
        const char* names[3] = {"InputA", "InputB", "InputC"};
        for (int k = 0; k < 3; ++k) {
            const float kv = float(int16_t(knob(in, names[k], 0) & 0xFFFF)) / 32767.0f;
            v[k][0] = v[k][1] = kv;
        }
        for (const Conn& c : conns_) {
            if (c.dst != id) continue;
            if (!c.prepped) prep_conn(c);
            const int k = c.math_k;
            if (k < 0) continue;
            auto it = ins_.find(c.src);
            if (it == ins_.end()) continue;
            eval(c.src, it->second);
            const Instrument& s = it->second;
            if (c.src_side == 1) v[k][0] = v[k][1] = s.out_l;
            else if (c.src_side == 2) v[k][0] = v[k][1] = s.out_r;
            else { v[k][0] = s.out_l; v[k][1] = s.out_r; }
        }
        for (int ch = 0; ch < 2; ++ch) {
            float o;
            switch (in.op) {
            case Instrument::Op::TimesPlus: o = v[0][ch] * v[1][ch] + v[2][ch]; break;
            case Instrument::Op::Sub:       o = v[0][ch] - v[1][ch]; break;
            case Instrument::Op::Add:       o = v[0][ch] + v[1][ch]; break;
            default:                        o = v[0][ch] * v[1][ch]; break;
            }
            (ch ? r : l) = std::clamp(o, -1.0f, 1.0f);    // the DSP's arithmetic saturates
        }
        break;
    }
    default:     // Mixer, Output, Effect: sum the inputs
        if (running || in.kind == Kind::Effect) {
            for (const Conn& c : conns_) {
                if (c.dst != id) continue;
                if (!c.prepped) prep_conn(c);
                if (!c.dst_input) continue;
                auto it = ins_.find(c.src);
                if (it == ins_.end()) continue;
                eval(c.src, it->second);
                const Instrument& s = it->second;
                float sl, sr;
                if (c.src_side == 1) sl = sr = s.out_l;
                else if (c.src_side == 2) sl = sr = s.out_r;
                else { sl = s.out_l; sr = s.out_r; }
                float gl = 1, gr = 1;
                if (in.kind == Kind::Mixer) {
                    if (c.gver != in.kver) {
                        if (in.stereo) {
                            c.gl = knob(in, c.lg.c_str(), knob(in, c.g.c_str(), 0)) / 32767.0f;
                            c.gr = knob(in, c.rg.c_str(), knob(in, c.g.c_str(), 0)) / 32767.0f;
                        } else c.gl = c.gr = knob(in, c.g.c_str(), 0) / 32767.0f;
                        c.gver = in.kver;
                    }
                    gl = c.gl; gr = c.gr;
                }
                if (c.dst_side == 1) { l += (sl + sr) * 0.5f * gl; continue; }
                if (c.dst_side == 2) { r += (sl + sr) * 0.5f * gr; continue; }
                l += sl * gl; r += sr * gr;
            }
            if (in.kind == Kind::Mixer && !in.stereo) r = l;
        }
        break;
    }
    in.out_l = l; in.out_r = r;
    in.stamp = stamp_;
    in.busy = false;
}

// ---------------------------------------------------------------------------
// patches (see Audio::Patch)
// ---------------------------------------------------------------------------
//
// The description is a list of words: "block Noise type noise", "knob
// FilterCutoff range [-32768,32767] default 124", "connect FilterCutoff dest
// to Filter frequency" (a knob into a block's port), "connect Noise result to
// Filter input" (a block's output), "... to Output" (the patch's output), and
// for each envelope "create PitchEnv-data= 0 , 0 ,= 1 , 32767 , ... =
// PitchEnv-data 10 $" PitchEnv" 0 new.envelope", over several lines (points as milliseconds and
// level, for the envelope block of that name).
std::shared_ptr<const Audio::Patch> Audio::Patch::parse(const std::string& text) {
    std::vector<std::string> w;
    {
        std::string cur;
        for (char ch : text) {
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\0') { if (!cur.empty()) w.push_back(cur), cur.clear(); }
            else cur += ch;
        }
        if (!cur.empty()) w.push_back(cur);
    }
    auto p = std::make_shared<Patch>();
    auto block_of = [&](const std::string& n) {
        for (size_t i = 0; i < p->blocks.size(); ++i) if (p->blocks[i].name == n) return int(i);
        return -1;
    };
    auto knob_of = [&](const std::string& n) {
        for (size_t i = 0; i < p->knobs.size(); ++i) if (p->knobs[i].name == n) return int(i);
        return -1;
    };
    auto lower = [](std::string t) { for (char& ch : t) ch = char(std::tolower(uint8_t(ch))); return t; };
    for (size_t i = 0; i < w.size(); ++i) {
        if (w[i] == "block" && i + 3 < w.size() && w[i + 2] == "type") {
            Block b; b.name = w[i + 1];
            const std::string t = lower(w[i + 3]);
            b.type = has(t, "noise") ? Type::Noise : has(t, "saw") ? Type::Saw : has(t, "tri") ? Type::Triangle
                   : (has(t, "square") || has(t, "pulse")) ? Type::Square : has(t, "sine") ? Type::Sine
                   : has(t, "filter") ? Type::Filter : has(t, "envelope") ? Type::Envelope
                   : (has(t, "sampl") && !old_patch_sampler()) ? Type::Sampler : Type::Pass;
            // Blade Force's helicopter (Copter.dsp) is red noise through a
            // filter whose frequency a pulse LFO swings by way of a timesplus
            // block. TDORT_OLD_PATCH_BLOCKS=1: the three read as plain noise,
            // a full-speed square wave and a pass-through, as before.
            if (!old_patch_blocks()) {
                if (has(t, "timesplus")) b.type = Type::TimesPlus;
                else if (has(t, "rednoise")) b.type = Type::RedNoise;
                b.lfo = has(t, "lfo");
                b.pulse = has(t, "pulse");
            }
            p->blocks.push_back(b);
            i += 3;
        } else if (w[i] == "knob" && i + 1 < w.size()) {
            Knob k; k.name = w[i + 1];
            k.dotted = k.name;
            if (size_t u = k.dotted.rfind('_'); u != std::string::npos) k.dotted[u] = '.';   // "PitchEnv_incr" is the knob "PitchEnv.incr"
            for (size_t j = i + 2; j + 1 < w.size() && j < i + 6; ++j) {
                if (w[j] == "default") { k.def = int32_t(std::strtol(w[j + 1].c_str(), nullptr, 10)); break; }
                if (w[j] == "range") {          // "[-2147483648,2147483647]": wider than 16 bits
                    const std::string& rg = w[j + 1];
                    const size_t comma = rg.find(',');
                    if (rg.size() > 2 && comma != std::string::npos) {
                        const long long lo = std::strtoll(rg.c_str() + 1, nullptr, 10), hi = std::strtoll(rg.c_str() + comma + 1, nullptr, 10);
                        k.wide = lo < -32768 || hi > 65535;
                    }
                }
            }
            p->knobs.push_back(k);
        } else if (w[i] == "connect" && i + 3 < w.size()) {
            Link l;
            size_t j = i + 2;
            const std::string& src = w[i + 1];
            if (w[j] == "dest" || w[j] == "result") ++j;
            // Any other output named before "to" ("connect SynthWave2 output
            // to Summer beta", "connect Filter output to Output": Shockwave
            // 2's patch). Such links were dropped, so the patch made no
            // sound. TDORT_OLD_PATCH_LINKS=1: dropped, as before.
            else if (j + 1 < w.size() && w[j + 1] == "to" && !old_patch_links()) ++j;
            if (j >= w.size() || w[j] != "to") continue;
            const int kb = block_of(src), kk = knob_of(src);
            if (kb >= 0) l.src = kb;
            else if (kk >= 0) { l.src = kk; l.from_knob = true; }
            else continue;          // an injack: driven by the folio, not modelled
            if (j + 1 >= w.size()) continue;
            const std::string& dst = w[j + 1];
            if (dst == "Output") l.dst = -1;
            else {
                l.dst = block_of(dst);
                if (l.dst < 0 || j + 2 >= w.size()) continue;
                l.port = lower(w[j + 2]);
            }
            p->links.push_back(l);
        } else if (w[i] == "create" && i + 1 < w.size() && w[i + 1].find("-data") != std::string::npos) {
            std::string data = w[i + 1];                                          // "PitchEnv-data", or "PitchEnv-data=" run together
            if (!data.empty() && data.back() == '=') data.pop_back();
            if (data.size() < 6 || data.compare(data.size() - 5, 5, "-data") != 0) continue;
            const std::string env = data.substr(0, data.size() - 5);
            std::vector<int32_t> nums;
            size_t j = i + 2;
            for (; j < w.size() && w[j] != data; ++j) {
                const std::string& t = w[j];
                if (t.empty() || t == "," || t == "=" || t == ",=") continue;
                char* e = nullptr;
                const long v = std::strtol(t.c_str(), &e, 10);
                if (e != t.c_str()) nums.push_back(int32_t(v));
            }
            if (int b = block_of(env); b >= 0)
                for (size_t k = 0; k + 1 < nums.size(); k += 2) p->blocks[size_t(b)].env.push_back({nums[k], nums[k + 1]});
            i = j;
        }
    }
    if (p->blocks.empty()) return nullptr;
    return p;
}

void Audio::set_patch(int32_t id, const std::string& text) {
    Instrument* in = instrument(id);
    if (!in) return;
    auto p = Patch::parse(text);
    if (!p) return;
    in->kind = Kind::Patch;
    in->patch_src = text;
    in->patch = p;
    if (!old_dsp_blocks())
        for (const Patch::Block& b : p->blocks)
            if (b.type == Patch::Type::Noise || b.type == Patch::Type::RedNoise) { console_noise_table(); break; }   // made now, not mid-sound
    for (const Patch::Block& b : p->blocks)
        if (b.type == Patch::Type::Sampler) { in->freq_unit = 0x8000; in->c_freq_ver = ~0ull; break; }   // as sampler.dsp
    in->pst.assign(p->blocks.size() * 4, 0.0);
}

static bool old_patch_filter() {
    static const bool v = std::getenv("TDORT_OLD_PATCH_FILTER") != nullptr;
    return v;
}

// The DSP's building blocks as measured on the console: a probe program
// (tools/reference/dspprobe) plays noise.dsp, sawtooth.dsp and svfilter.dsp
// at known settings on the reference emulator, and analyze.py reads the
// recording. What it showed, and what follows here:
//  - svfilter is a state-variable filter with coefficient Frequency (knob /
//    32768) and damping Resonance (knob / 32768). Its states saturate at
//    full scale. Output is LowPass x Amplitude. With no damping it rings at
//    its own frequency, and keeps ringing, even with a quiet input. The
//    standalone svfilter.dsp goes no higher than 0.5 and takes Resonance
//    below 0 as 0; the filter block in a patch (patchprobe.c plays Shock
//    Wave's own patches) goes up to 1.0 (7350 Hz: Shock Wave's and
//    JumpGate's cockpit beep) and takes negative Resonance as negative
//    damping, a ring that grows to full scale (the shot's -32000; the
//    engine's -32768 at idle). The patch filter fitted before (damping
//    1 + Resonance) never rang: the cockpit patch (Resonance 0) hums at the
//    filter's own 643 Hz on the console.
//  - noise is full-scale but not white: neighbouring samples are
//    anti-correlated (-0.47), the spectrum is lumpy with little below 250 Hz
//    (kNoisePsdDb), and it nearly repeats every 926 samples. Amplitude
//    scales it. White noise had 10 dB too much in the band Shock Wave's
//    engine filter picks out (100 Hz).
//  - sawtooth: Amplitude scales it (0x1B77 gives 21%). sawtooth.dsp stops
//    at 0x2000 (5512 Hz); the block in a patch does not (the beep's 13111
//    plays at 8823 Hz).
// TDORT_OLD_DSP_BLOCKS=1: the blocks as before (filter fit, white noise and
// oscillators at full level whatever drives their amplitude).
// Shockwave 2's patch (PXSW2MondoPatch: noise and a sawtooth through an add
// block into a filter) made no sound: the cockpit's start-up sweep and the
// sounds of the A and C buttons were silent. Its links name the block's
// output ("connect Filter output to Output"), which the reader skipped, the
// add block's inputs (alpha, beta) were dropped, and knobs above 32767 were
// not wrapped to 16 bits. mondoprobe.c plays the patch on the console: the
// sawtooth and filter settings now match it to within 1 dB.
// TDORT_OLD_PATCH_LINKS=1: as before.
static bool old_patch_links() {
    static const bool v = std::getenv("TDORT_OLD_PATCH_LINKS") != nullptr;
    return v;
}

// Road Rash plays the guitar and bass of its race music through patches with
// a sample player in them (Grng2_GtrBass_NoSamp.pch: the game attaches each
// note's sample to the instrument). Patches had no sample player, so those
// notes made no sound. TDORT_OLD_PATCH_SAMPLER=1: silent, as before.
static bool old_patch_blocks() {
    static const bool v = std::getenv("TDORT_OLD_PATCH_BLOCKS") != nullptr;
    return v;
}

static bool old_patch_sampler() {
    static const bool v = std::getenv("TDORT_OLD_PATCH_SAMPLER") != nullptr;
    return v;
}

static bool old_dsp_blocks() {
    static const bool v = std::getenv("TDORT_OLD_DSP_BLOCKS") != nullptr;
    return v;
}

// From noise_psd.py on the probe's recordings of the console.
// 34 windows of 8192 samples; bin i covers 20 x 2^(i/24) Hz upward
static const float kNoisePsdDb[242] = {
    -14.2f, -14.2f, -14.2f, -14.2f, -14.2f, -14.2f, -14.2f, -11.8f, -11.8f, -11.8f, -11.8f, -11.8f,
    -11.8f, -11.8f, -16.8f, -16.8f, -16.8f, -16.8f, -16.8f, -14.2f, -14.2f, -14.2f, -14.2f, -14.2f,
    -15.6f, -15.6f, -15.6f, -15.6f, -15.6f, -18.1f, -18.1f, -18.1f, -18.1f, -16.6f, -16.6f, -16.6f,
    -21.6f, -21.6f, -21.6f, -19.4f, -19.4f, -19.4f, -20.8f, -20.8f, -20.8f, -21.0f, -21.0f, -19.6f,
    -19.6f, -19.5f, -19.5f, -19.5f, -13.8f, -13.8f, -13.7f, -13.7f, -16.9f, -12.2f, -12.2f, -10.8f,
    -10.8f, -12.4f, -16.1f, -16.1f, -14.3f, -5.5f, -5.5f, -8.2f, -12.1f, -14.6f, -14.6f, -21.3f,
    -19.7f, -19.4f, -22.4f, -21.5f, -17.5f, -17.8f, -19.2f, -18.9f, -22.2f, -21.3f, -18.0f, -16.8f,
    -8.4f, -6.9f, -14.0f, -14.3f, -16.9f, -12.3f, -4.4f, -5.0f, 7.1f, -8.0f, -21.2f, -11.6f,
    -15.7f, -19.8f, -14.4f, -19.5f, -17.3f, 1.3f, 7.3f, -12.6f, -19.9f, -19.3f, -17.7f, -22.9f,
    -20.7f, -14.3f, -18.5f, -19.5f, -6.2f, -13.0f, -11.5f, -11.0f, -1.4f, -11.7f, -3.8f, -14.0f,
    -15.1f, -7.9f, -17.1f, -22.2f, -20.8f, -6.4f, -1.3f, -17.3f, -15.7f, -2.5f, -5.5f, -7.9f,
    -12.6f, -17.1f, -20.7f, -17.3f, -9.2f, -15.8f, -17.2f, -13.3f, -6.2f, 2.5f, -12.2f, -17.5f,
    -9.8f, -15.7f, -20.6f, 7.1f, -6.4f, -11.6f, -8.0f, -15.1f, -18.8f, -8.0f, -13.7f, -7.4f,
    -15.4f, -18.8f, -11.4f, -6.8f, -5.6f, -9.3f, -1.8f, -18.2f, -9.3f, -4.5f, -11.6f, -19.8f,
    -10.5f, -8.6f, -13.3f, -1.9f, 0.1f, -12.1f, -11.7f, -16.0f, 12.8f, -13.2f, -12.3f, -9.5f,
    -5.8f, -12.2f, -1.0f, -5.8f, -8.5f, -12.5f, -4.7f, -5.5f, -12.9f, -8.1f, -13.4f, 10.7f,
    -14.6f, -4.6f, -12.8f, -7.3f, -5.7f, -10.7f, -7.0f, -14.8f, 3.8f, -10.4f, 0.0f, -1.4f,
    -10.1f, -9.6f, -7.0f, -1.4f, -10.8f, -6.9f, -4.3f, -8.3f, -9.5f, -5.5f, -7.6f, 2.0f,
    -4.8f, -9.3f, -10.2f, -0.2f, -1.6f, -0.6f, -7.2f, -7.7f, -3.0f, -1.7f, -6.0f, -3.4f,
    -8.8f, -6.5f, 2.6f, -4.8f, 2.4f, -2.4f, -1.0f, -5.1f, 1.7f, -6.5f, 10.8f, 10.8f,
    -3.6f, 1.5f,
};

// In-place radix-2 FFT (n a power of two); inverse without the 1/n.
static void fft(std::vector<std::complex<double>>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 6.283185307179586 / double(len) * (inverse ? 1 : -1);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t k = 0; k < len / 2; ++k, w *= wl) {
                const std::complex<double> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
        }
    }
}

// 65536 samples (1.5 s, looped) of noise with the console's spectrum and,
// like the console's, evenly spread values over the full range: white noise
// shaped by kNoisePsdDb, then a few rounds of putting the values back on an
// even spread and the spectrum back to the measured one. Made once (about
// a fifth of a second), when the first instrument with noise is loaded.
static const std::vector<float>& console_noise_table() {
    static const std::vector<float> table = [] {
        constexpr size_t N = 65536;
        std::vector<double> mag(N / 2 + 1);
        for (size_t i = 0; i <= N / 2; ++i) {
            const double hz = double(i) * 44100.0 / double(N);
            double db = kNoisePsdDb[0];
            if (hz > 20) {
                const double pos = std::log2(hz / 20.0) * 24.0;
                const int k = std::min(int(pos), int(sizeof kNoisePsdDb / sizeof kNoisePsdDb[0]) - 1);
                db = kNoisePsdDb[k];
            }
            mag[i] = i == 0 ? 0.0 : std::pow(10.0, db / 20.0);
        }
        std::vector<double> sorted(N);
        for (size_t i = 0; i < N; ++i) sorted[i] = (double(i) + 0.5) / double(N) * 2.0 - 1.0;   // the even spread
        std::vector<double> x(N);
        uint32_t r = 0x2545F491u;
        for (double& v : x) { r = r * 1664525u + 1013904223u; v = double(int32_t(r)) / 2147483648.0; }
        std::vector<std::complex<double>> a(N);
        std::vector<size_t> order(N);
        for (int round = 0; round < 8; ++round) {
            for (size_t i = 0; i < N; ++i) a[i] = x[i];
            fft(a, false);
            for (size_t i = 0; i <= N / 2; ++i) {
                const double m = std::abs(a[i]);
                a[i] = m > 0 ? a[i] * (mag[i] / m) : std::complex<double>(mag[i], 0);
                if (i > 0 && i < N / 2) a[N - i] = std::conj(a[i]);
            }
            fft(a, true);
            for (size_t i = 0; i < N; ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](size_t p, size_t q) { return a[p].real() < a[q].real(); });
            for (size_t i = 0; i < N; ++i) x[order[i]] = sorted[i];
        }
        return std::vector<float>(x.begin(), x.end());
    }();
    return table;
}

// Sample n of the console-like noise; the seed picks where in the loop it
// starts, so voices differ.
static float console_noise(uint32_t seed, uint32_t n) {
    const std::vector<float>& t = console_noise_table();
    return t[(n + seed * 2654435761u) & (t.size() - 1)];
}

float Audio::patch_block(Instrument& in, int b, int depth) {
    const Patch& p = *in.patch;
    if (in.pstamp[size_t(b)] == stamp_ || depth > 16) return in.pval[size_t(b)];
    in.pstamp[size_t(b)] = stamp_;
    // Each port is the sum of what is connected to it, on the DSP's scale
    // (a knob's value / 32768); amplitude is 1 when nothing drives it.
    float amp = 0, freq = 0, input = 0, res = 0, req = 0, incr = 0, pw = 0, abc[3] = {0, 0, 0};
    bool has_amp = false, has_req = false;
    for (const Patch::Link& l : p.links) {
        if (l.dst != b) continue;
        float v;
        if (l.from_knob) {
            const Patch::Knob& k = p.knobs[size_t(l.src)];
            const int32_t raw = knob(in, k.dotted.c_str(), knob(in, k.name.c_str(), k.def));
            // The DSP takes a knob's value as 16 bits: on the console 65535
            // is -1 (Shockwave 2's knobs have the range 0-65535; the probe
            // sets FilterAmp 65535 and hears nothing).
            // A knob with a wider range (Road Rash's sample Frequency, range
            // 32 bits, default 33000) keeps its value.
            v = float(old_patch_links() || k.wide ? raw : int16_t(uint16_t(raw))) / 32768.0f;
        } else v = patch_block(in, l.src, depth + 1);
        const std::string& port = l.port;
        if (port == "amplitude") { amp += v; has_amp = true; }
        else if (port == "frequency") freq += v;
        else if (port == "input") input += v;
        // An add block's two inputs (Shockwave 2's patch mixes its noise and
        // sawtooth with one before the filter). TDORT_OLD_PATCH_LINKS=1:
        // dropped, as before.
        else if ((port == "alpha" || port == "beta") && !old_patch_links()) input += v;
        else if (port == "resonance") res += v;
        else if (port == "request") { req += v; has_req = true; }
        else if (port == "increment") incr += v;
        else if (port == "pulsewidth") pw += v;
        else if (port == "inputa") abc[0] += v;
        else if (port == "inputb") abc[1] += v;
        else if (port == "inputc") abc[2] += v;
    }
    if (!has_amp) amp = 1.0f;
    double* st = &in.pst[size_t(b) * 4];
    const Patch::Block& blk = p.blocks[size_t(b)];
    float out = 0;
    switch (blk.type) {
    case Patch::Type::Noise:
        if (!old_dsp_blocks()) {
            const uint32_t n = uint32_t(st[0]);
            st[0] = double(uint32_t(n + 1));
            out = console_noise(in.noise ^ uint32_t(b * 0x51ED27u), n) * amp;
            break;
        }
        in.noise = in.noise * 1664525u + 1013904223u;
        // Full level whatever drives its amplitude: Shock Wave's shot gives
        // its noise 500 and still fires as loud as on the console.
        out = float(int32_t(in.noise)) / 2147483648.0f;
        break;
    case Patch::Type::Saw: case Patch::Type::Triangle: case Patch::Type::Square: case Patch::Type::Sine: {
        // Frequency on the oscillators' scale: the phase moves by the knob
        // value / 65536 of a cycle each output frame.
        // An _lfo oscillator (pulse_lfo, triangle_lfo: a 32-bit phase,
        // PhaseHigh/PhaseLow) runs 256 times slower: Blade Force's rotor
        // pulse at Speed 3000 beats about 8 times a second.
        st[0] += double(freq) * (blk.lfo ? 0.5 / 256.0 : 0.5);
        st[0] -= std::floor(st[0]);
        const double ph = st[0];
        float v = blk.type == Patch::Type::Saw ? float(ph * 2 - 1)
                : blk.type == Patch::Type::Triangle ? float(ph < 0.5 ? ph * 4 - 1 : 3 - ph * 4)
                : blk.type == Patch::Type::Square ? (blk.pulse ? (ph * 2 - 1 < pw ? 1.0f : -1.0f) : (ph < 0.5 ? 1.0f : -1.0f))
                : float(std::sin(ph * 6.283185307179586));
        // Full level whatever drives its amplitude, like the noise and the
        // envelopes: Operation JumpGate's missile plays the cockpit patch
        // (a sawtooth through a filter, Amplitude wired to both) at about a
        // fifth of full level, and with the level applied twice it was all
        // but silent (about 200 in 32767). TDORT_OLD_OSC_AMP=1: scaled.
        static const bool old_osc_amp = std::getenv("TDORT_OLD_OSC_AMP") != nullptr;
        out = old_osc_amp || !old_dsp_blocks() ? v * amp : v;
        break;
    }
    case Patch::Type::Filter: {
        // State-variable filter (low-pass output). Its scales were fitted to
        // recordings of the console (the Opera emulator, which runs the DSP
        // code) firing and flying in Shock Wave's first mission: the
        // coefficient is Frequency f / (1 + 2f) (as given for low settings,
        // toward 0.33 at the top), the damping 1 + Resonance / 4, and the
        // output half the input's level.
        // Fitted again to the shot's spectrum on the console (issue #13: its
        // pitch was off). Its Resonance of -32000 makes the filter ring at its
        // frequency, a "zap" that follows the pitch envelope and peaks near
        // 2.8 kHz: damping 1 + 0.97 x Resonance, coefficient f (1 - 0.62 f),
        // as given for low settings and 0.38 at the top (see below for its
        // level). With damping 1 + Resonance / 4 the shot had 4% of its sound
        // at 2.5-3 kHz (the console 26%) and more below 500 Hz: a lower,
        // duller shot.
        // Shock Wave's engine and cockpit hum (Resonance 15396 and 0, low
        // frequencies) change little. TDORT_OLD_PATCH_FILTER=1: as before.
        if (!old_dsp_blocks()) {
            // As measured (see old_dsp_blocks): states saturate at full scale.
            const double q = std::max(-1.0, double(res));
            const double f = std::clamp(double(freq), 0.0, 1.0);
            double& low = st[0]; double& band = st[1];
            const double high = std::clamp(double(input) - low - q * band, -1.0, 1.0);
            band = std::clamp(band + f * high, -1.0, 1.0);
            low = std::clamp(low + f * band, -1.0, 1.0);
            out = float(low) * amp;
            break;
        }
        const bool oldf = old_patch_filter();
        const double q = oldf ? std::clamp(1.0 + double(res) * 0.25, 0.05, 2.0) : std::clamp(1.0 + double(res) * 0.97, 0.02, 2.0);
        const double fx = std::max(0.0, double(freq));
        const double f = std::min(oldf ? fx / (1.0 + 2.0 * fx) : std::min(fx, 1.0) * (1.0 - 0.62 * std::min(fx, 1.0)), 1.98 - q);
        double& low = st[0]; double& band = st[1];
        low += f * band;
        const double high = double(input) - low - q * band;
        band += f * high;
        if (!std::isfinite(low) || !std::isfinite(band) || std::fabs(low) > 64 || std::fabs(band) > 64) low = band = 0;
        // A ringing filter (damping under 1) is turned down by the square
        // root of its damping, which keeps the shot at the console's level.
        const double ring = oldf ? 1.0 : std::sqrt(std::min(q, 1.0));
        out = float(std::clamp(low, -4.0, 4.0) * ring) * amp * 0.5f;
        break;
    }
    case Patch::Type::Envelope: {
        double level;
        if (!blk.env.empty()) {
            // The envelope's points (ms, level), from when the patch started;
            // after the last it stays at the last level.
            const double t = st[1];
            st[1] += 1000.0 / kRate;
            level = blk.env.back().second;
            for (size_t k = 1; k < blk.env.size(); ++k) {
                const auto& a = blk.env[k - 1];
                const auto& z = blk.env[k];
                if (t < z.first) {
                    const double span = std::max(1, z.first - a.first);
                    level = a.second + (z.second - a.second) * std::clamp((t - a.first) / span, 0.0, 1.0);
                    break;
                }
            }
            level /= 32767.0;
        } else {
            // No points: the level moves toward Request by Increment a frame.
            const double target = has_req ? double(req) : 1.0;
            const double step = std::max(0.0, double(incr));
            double& cur = st[2];
            if (step <= 0 || std::fabs(target - cur) <= step) cur = target;
            else cur += target > cur ? step : -step;
            level = cur;
        }
        // Full level whatever drives its amplitude (the shot's volume
        // envelope is given 4095 and played at full level) when its filter
        // never rang; Amplitude scales it as measured (see old_dsp_blocks).
        out = old_dsp_blocks() ? float(level) : float(level) * amp;
        break;
    }
    case Patch::Type::Pass:
        out = input * amp;
        break;
    case Patch::Type::TimesPlus:
        // A x B + C, saturated, as timesplus.dsp (Blade Force's helicopter
        // sets its filter's frequency with one).
        out = std::clamp(abc[0] * abc[1] + abc[2], -1.0f, 1.0f);
        break;
    case Patch::Type::RedNoise: {
        // rednoise.dsp (NoisePhase, OldNoise, NewNoise, Fraction): a new
        // random value each time the phase wraps (Frequency / 65536 of a
        // wrap a frame), joined to the last by a straight line. Blade
        // Force's helicopter gives it about 750: a low rumble, not hiss.
        double& ph = st[0]; double& oldn = st[1]; double& newn = st[2]; double& n = st[3];
        ph += double(freq) * 0.5;
        while (ph >= 1.0) {
            ph -= 1.0;
            oldn = newn;
            newn = console_noise(in.noise ^ uint32_t(b * 0x51ED27u), uint32_t(n));
            n = double(uint32_t(n + 1));
        }
        out = float(oldn + (newn - oldn) * ph) * amp;
        break;
    }
    case Patch::Type::Sampler: {
        // A sample player in the patch plays the samples attached to the
        // instrument, as sampler.dsp does (Frequency 0x8000 = the recorded
        // speed; see set_patch), times its amplitude.
        if (freq != 0) { in.c_freq = int32_t(double(freq) * 32768.0); in.c_freq_ver = in.kver; }
        float l = 0, r = 0;
        for (size_t k = 0; k < in.atts.size(); ++k) {
            const int32_t aid = in.atts[k];
            Attachment& a = atts_[aid];
            if (!a.active || a.envelope) continue;
            if (!sampler_frame(in, a, l, r) && a.ended_flag) { a.ended_flag = false; attachment_ended(aid, a, in); }
        }
        out = (l + r) * 0.5f * amp;
        break;
    }
    }
    in.pval[size_t(b)] = out;
    return out;
}

float Audio::patch_run(Instrument& in) {
    if (!in.patch) return 0;
    const Patch& p = *in.patch;
    if (in.pst.size() != p.blocks.size() * 4) in.pst.assign(p.blocks.size() * 4, 0.0);
    if (in.pstamp.size() != p.blocks.size()) { in.pstamp.assign(p.blocks.size(), 0); in.pval.assign(p.blocks.size(), 0.0f); }
    float out = 0;
    for (const Patch::Link& l : p.links)
        if (l.dst < 0 && !l.from_knob) out += patch_block(in, l.src, 0);
    return std::clamp(out, -1.0f, 1.0f);
}

std::string Audio::describe() const {
    std::string s;
    char b[96];
    for (const auto& [id, in] : ins_) {
        if (in.st == Instrument::St::Stopped) continue;
        int active = 0;
        for (int32_t a : in.atts) { auto it = atts_.find(a); if (it != atts_.end() && it->second.active) ++active; }
        std::snprintf(b, sizeof b, " %d:%s%s%s(%d/%d att, out %.2f)", id, in.tmpl.c_str(),
                      in.st == Instrument::St::Released ? "/rel" : "", in.paused ? "/pause" : "", active, int(in.atts.size()),
                      std::max(std::fabs(in.out_l), std::fabs(in.out_r)));
        s += b;
    }
    return s;
}

void Audio::mix(int16_t* out, int frames) {
    // DAC: every running mixer / output instrument whose output goes nowhere else.
    std::vector<int32_t> dac;
    for (auto& [id, in] : ins_) {
        // Mixers and output instruments feed the DAC, and so do the "duck"
        // movie players (adpcmduck22S.dsp), which have no output port.
        const bool direct = in.kind == Kind::Sampler && in.data_duck;
        if (in.kind != Kind::Mixer && in.kind != Kind::Output && !direct) continue;
        bool feeds = false;
        for (const Conn& c : conns_) if (c.src == id) { feeds = true; break; }
        if (!feeds) dac.push_back(id);
    }
    for (auto& [id, in] : ins_) if (in.vpp) vpp_run(in);
    for (int i = 0; i < frames; ++i) {
        ++stamp_;
        float l = 0, r = 0;
        for (int32_t id : dac) {
            Instrument& in = ins_[id];
            eval(id, in);
            l += in.out_l; r += in.out_r;
        }
        // Instruments nobody listens to still advance (their cues must fire).
        for (auto& [id, in] : ins_) if (in.stamp != stamp_ && in.kind == Kind::Sampler) eval(id, in);
        out[2 * i]     = int16_t(std::clamp(l * 32767.0f, -32768.0f, 32767.0f));
        out[2 * i + 1] = int16_t(std::clamp(r * 32767.0f, -32768.0f, 32767.0f));
    }
    frames_out_ += uint64_t(frames);
}

double Audio::attachment_bytes_per_frame(int32_t att) {
    const Attachment* a = attachment(att);
    const Sample* s = a ? sample(a->sample) : nullptr;
    if (!s || !s->frames) return 1.0;
    const Instrument* in = instrument(a->ins);
    if (in && (in->data_bits || in->data_sdx2 || in->data_adp4 || in->data_duck)) {
        const int ch = two_fifo_player(*in) ? 1
                     : (in->stereo || (in->data_adp4 && std::getenv("TDORT_ADP_STEREO"))) ? 2 : std::max(1, s->channels);
        if (in->data_duck) return 1.0;
        if (in->data_sdx2) return double(ch);
        if (in->data_adp4) return 0.5 * ch;
        return double(std::max(1, in->data_bits / 8) * ch);
    }
    return double(s->bytes) / double(s->frames);
}

} // namespace tdort
