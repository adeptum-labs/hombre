/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#include "check.hpp"
#include "hda_codec.hpp"

#include <cstddef>
#include <initializer_list>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kAmpCaps = (0x40u << 8) | 0x40u;
constexpr u32 kVendorIds = 0x10ec0268u;  // Realtek ALC268

// Pin default configurations.
constexpr u32 kFixedSpeaker = 0x99130110u;
constexpr u32 kHeadphoneJack = 0x0121101fu;
constexpr u32 kLineOutJack = 0x01014010u;
constexpr u32 kMicJack = 0x01a19840u;
constexpr u32 kFixedMic = 0x90a60130u;
constexpr u32 kLineInJack = 0x0181303fu;

struct SentVerb {
    u32 codec;
    u32 node;
    u32 verb;
    u32 payload;
};

struct FakeNode {
    u32 function_type = 0;
    u32 widget_caps = 0;
    u32 first_widget = 0;
    u32 widget_count = 0;
    u32 pin_caps = 0;
    u32 config = 0;
    u32 out_amp_caps = 0;
    u32 in_amp_caps = 0;
    u16 connections[kHdaMaxConnections] = {};
    u32 connection_count = 0;
    u32 power_state = 3;
    u32 pin_control = 0;
    u32 eapd = 0;
    u32 select = 0;
    u32 converter_format = 0;
    u32 stream_id = 0;
    bool present = false;
};

constexpr u32 caps(u32 type, u32 flags) {
    return (type << kHdaWidgetTypeShift) | flags;
}

struct FakeCodec {
    u32 address = 0;
    u32 first_function = 0;
    u32 function_count = 0;
    FakeNode root;
    FakeNode nodes[kHdaMaxNodes];

    u32 parameter(u32 node, u32 id) const {
        if (node == 0) {
            if (id == kHdaParamNodeCount) {
                return (first_function << 16) | function_count;
            }
            if (id == kHdaParamVendorId) {
                return kVendorIds;
            }
            if (id == kHdaParamSubsystemId) {
                return 0x10251234u;
            }
            return 0;
        }
        const FakeNode& n = nodes[node];
        if (id == kHdaParamNodeCount) {
            return (n.first_widget << 16) | n.widget_count;
        }
        if (id == kHdaParamFunctionType) {
            return n.function_type;
        }
        if (id == kHdaParamWidgetCaps) {
            return n.widget_caps;
        }
        if (id == kHdaParamPinCaps) {
            return n.pin_caps;
        }
        if (id == kHdaParamInAmpCaps) {
            return n.in_amp_caps != 0 ? n.in_amp_caps : kAmpCaps;
        }
        if (id == kHdaParamOutAmpCaps) {
            return n.out_amp_caps != 0 ? n.out_amp_caps : kAmpCaps;
        }
        if (id == kHdaParamConnectionLength) {
            return n.connection_count;
        }
        return 0;
    }

    u32 connection_entry(u32 node, u32 index) const {
        const FakeNode& n = nodes[node];
        u32 response = 0;
        for (u32 i = 0; i < 4 && index + i < n.connection_count; ++i) {
            response |= static_cast<u32>(n.connections[index + i]) << (8 * i);
        }
        return response;
    }

    u32 handle(u32 node, u32 verb, u32 payload) {
        if (node >= kHdaMaxNodes) {
            return 0;
        }
        FakeNode& n = node == 0 ? root : nodes[node];
        if (verb == kHdaVerbGetParameter) {
            return parameter(node, payload);
        }
        if (verb == kHdaVerbGetConnectionEntry) {
            return connection_entry(node, payload);
        }
        if (verb == kHdaVerbGetConfigDefault) {
            return n.config;
        }
        if (verb == kHdaVerbGetEapd) {
            return n.eapd;
        }
        if (verb == kHdaVerbGetPinSense) {
            return n.present ? kHdaPinSensePresent : 0;
        }
        if (verb == kHdaVerbSetConverterFormat) {
            n.converter_format = payload;
        } else if (verb == kHdaVerbSetAmpGainMute) {
            // Nothing to keep: the tests look for the verb itself.
        } else if (verb == kHdaVerbSetConnectionSelect) {
            n.select = payload;
        } else if (verb == kHdaVerbSetPowerState) {
            n.power_state = payload;
        } else if (verb == kHdaVerbSetChannelStreamId) {
            n.stream_id = payload;
        } else if (verb == kHdaVerbSetPinControl) {
            n.pin_control = payload;
        } else if (verb == kHdaVerbSetEapd) {
            n.eapd = payload;
        }
        return 0;
    }
};

struct FakeBus {
    FakeCodec* codecs[16] = {};
    std::vector<SentVerb> sent;

    static u32 send(void* ctx, u32 codec, u32 node, u32 verb, u32 payload) {
        FakeBus& bus = *static_cast<FakeBus*>(ctx);
        bus.sent.push_back(SentVerb{codec, node, verb, payload});
        if (codec >= 16 || bus.codecs[codec] == nullptr) {
            return kHdaVerbPending;
        }
        return bus.codecs[codec]->handle(node, verb, payload);
    }

    HdaVerbs verbs() { return HdaVerbs{this, &send}; }
};

void add_widget(FakeCodec& codec, u32 node, u32 type, u32 flags, u32 amp_caps) {
    FakeNode& n = codec.nodes[node];
    n.widget_caps = caps(type, flags);
    if ((flags & kHdaWidgetOutAmp) != 0) {
        n.out_amp_caps = amp_caps;
    }
    if ((flags & kHdaWidgetInAmp) != 0) {
        n.in_amp_caps = amp_caps;
    }
}

void connect(FakeCodec& codec, u32 node, std::initializer_list<u32> connections) {
    FakeNode& n = codec.nodes[node];
    for (const u32 connection : connections) {
        n.connections[n.connection_count++] = static_cast<u16>(connection);
    }
}

// A Realtek ALC268: DACs 0x02 and 0x03, output mixers 0x0c and 0x0d, an
// output selector 0x0f, pins 0x14 and 0x15, and the capture side around
// 0x10, 0x11 and 0x04 that the output paths must not wander into.
FakeCodec alc268(u32 address) {
    FakeCodec codec;
    codec.address = address;
    codec.first_function = 0x01;
    codec.function_count = 1;
    FakeNode& afg = codec.nodes[0x01];
    afg.function_type = kHdaAudioFunctionGroup;
    afg.first_widget = 0x02;
    afg.widget_count = 0x1c;
    afg.out_amp_caps = kAmpCaps;
    afg.in_amp_caps = kAmpCaps;

    add_widget(codec, 0x02, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);
    add_widget(codec, 0x03, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);

    add_widget(codec, 0x0c, kHdaWidgetMixer,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x0c, {0x02, 0x03});
    add_widget(codec, 0x0d, kHdaWidgetMixer,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x0d, {0x0f});
    add_widget(codec, 0x0f, kHdaWidgetSelector,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x0f, {0x02, 0x03});

    add_widget(codec, 0x10, kHdaWidgetSelector,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x10, {0x16, 0x17, 0x18});
    add_widget(codec, 0x11, kHdaWidgetMixer,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x11, {0x10});
    add_widget(codec, 0x04, 1u,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x04, {0x11});

    FakeNode& speaker = codec.nodes[0x14];
    speaker.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    speaker.pin_caps = kHdaPinOutput | kHdaPinEapd;
    speaker.config = kFixedSpeaker;
    connect(codec, 0x14, {0x0c});

    FakeNode& headphone = codec.nodes[0x15];
    headphone.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    headphone.pin_caps =
        kHdaPinOutput | kHdaPinHeadphoneDrive | kHdaPinPresenceDetect | kHdaPinEapd;
    headphone.config = kHeadphoneJack;
    connect(codec, 0x15, {0x0d});

    const u32 mic_pins[] = {0x16, 0x17, 0x18};
    const u32 mic_configs[] = {kMicJack, kFixedMic, kLineInJack};
    for (u32 i = 0; i < 3; ++i) {
        FakeNode& pin = codec.nodes[mic_pins[i]];
        pin.widget_caps = caps(kHdaWidgetPin, kHdaWidgetConnectionList | kHdaWidgetPowerControl);
        pin.config = mic_configs[i];
        connect(codec, mic_pins[i], {0x10});
    }
    return codec;
}

// The single fixed speaker of QEMU's hda-output codec.
FakeCodec qemu_output(u32 address) {
    FakeCodec codec;
    codec.address = address;
    codec.first_function = 0x01;
    codec.function_count = 1;
    FakeNode& afg = codec.nodes[0x01];
    afg.function_type = kHdaAudioFunctionGroup;
    afg.first_widget = 0x02;
    afg.widget_count = 2;
    afg.out_amp_caps = kAmpCaps;
    afg.in_amp_caps = kAmpCaps;

    add_widget(codec, 0x02, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);
    FakeNode& pin = codec.nodes[0x03];
    pin.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    pin.pin_caps = kHdaPinOutput;
    pin.config = kFixedSpeaker;
    connect(codec, 0x03, {0x02});
    return codec;
}

bool has_verb(const FakeBus& bus, u32 codec, u32 node, u32 verb) {
    for (const SentVerb& sent : bus.sent) {
        if (sent.codec == codec && sent.node == node && sent.verb == verb) {
            return true;
        }
    }
    return false;
}

u32 count_verbs(const FakeBus& bus, u32 codec, u32 node, u32 verb) {
    u32 count = 0;
    for (const SentVerb& sent : bus.sent) {
        if (sent.codec == codec && sent.node == node && sent.verb == verb) {
            ++count;
        }
    }
    return count;
}

bool has_unmute(const FakeBus& bus, u32 codec, u32 node, bool output) {
    for (const SentVerb& sent : bus.sent) {
        if (sent.codec == codec && sent.node == node && sent.verb == kHdaVerbSetAmpGainMute &&
            ((sent.payload & 0x8000u) != 0) == output && (sent.payload & 0x80u) == 0) {
            return true;
        }
    }
    return false;
}

void encodes_both_verb_forms() {
    CHECK_EQ(hda_encode_verb(0, 0x14, kHdaVerbGetParameter, 0x09),
             hda_verb(0, 0x14, kHdaVerbGetParameter, 0x09));
    CHECK_EQ(hda_encode_verb(1, 0x02, kHdaVerbSetAmpGainMute, 0xB04A),
             hda_verb16(1, 0x02, kHdaVerbSetAmpGainMute, 0xB04A));
}

void alc268_paths() {
    FakeCodec alc = alc268(0);
    FakeBus bus;
    bus.codecs[0] = &alc;
    u32 codec = 0;
    u32 group = 0;
    CHECK(hda_find_audio_codec(bus.verbs(), 0x1, codec, group));
    CHECK_EQ(codec, 0u);
    CHECK_EQ(group, 0x01u);

    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), codec, group) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);

    CHECK(state.has_speaker);
    CHECK(state.has_headphone);
    CHECK_EQ(state.speaker.nodes[0], 0x14u);
    CHECK_EQ(hda_path_converter(state.speaker), 0x02u);
    CHECK_EQ(state.headphone.nodes[0], 0x15u);
    CHECK_EQ(hda_path_converter(state.headphone), 0x03u);
    CHECK(state.headphone_sense);
    CHECK(!state.headphones);

    CHECK_EQ(alc.nodes[0x14].pin_control, kHdaPinControlOut);
    CHECK_EQ(alc.nodes[0x15].pin_control, kHdaPinControlOut | kHdaPinControlHeadphone);
    CHECK_EQ(alc.nodes[0x14].eapd & kHdaEapdEnable, kHdaEapdEnable);
    CHECK_EQ(alc.nodes[0x15].eapd & kHdaEapdEnable, kHdaEapdEnable);

    CHECK_EQ(alc.nodes[0x02].converter_format, kHdaStreamFormat);
    CHECK_EQ(alc.nodes[0x03].converter_format, kHdaStreamFormat);
    CHECK_EQ(alc.nodes[0x02].stream_id, static_cast<u32>(kHdaStreamTag) << 4);
    CHECK_EQ(alc.nodes[0x03].stream_id, static_cast<u32>(kHdaStreamTag) << 4);
    CHECK_EQ(alc.nodes[0x0f].select, 1u);

    const u32 path_nodes[] = {0x02, 0x03, 0x0c, 0x0d, 0x0f, 0x14, 0x15};
    for (const u32 node : path_nodes) {
        CHECK_EQ(alc.nodes[node].power_state, kHdaPowerD0);
    }
    CHECK_EQ(alc.nodes[0x01].power_state, kHdaPowerD0);

    CHECK(has_unmute(bus, 0, 0x02, true));
    CHECK(has_unmute(bus, 0, 0x03, true));
    CHECK(has_unmute(bus, 0, 0x14, true));
    CHECK(has_unmute(bus, 0, 0x15, true));
    CHECK(has_unmute(bus, 0, 0x0c, false));
    CHECK(has_unmute(bus, 0, 0x0d, false));
    CHECK(has_unmute(bus, 0, 0x0f, false));
}

void sense_mutes_the_speaker() {
    FakeCodec alc = alc268(0);
    FakeBus bus;
    bus.codecs[0] = &alc;
    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), 0, 0x01) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);

    alc.nodes[0x15].present = true;
    CHECK(hda_codec_poll_sense(state, bus.verbs()));
    CHECK(state.headphones);
    CHECK_EQ(alc.nodes[0x14].pin_control, 0u);
    CHECK_EQ(alc.nodes[0x15].pin_control, kHdaPinControlOut | kHdaPinControlHeadphone);

    CHECK(!hda_codec_poll_sense(state, bus.verbs()));
    CHECK_EQ(count_verbs(bus, 0, 0x14, kHdaVerbSetPinControl), 2u);

    alc.nodes[0x15].present = false;
    CHECK(hda_codec_poll_sense(state, bus.verbs()));
    CHECK(!state.headphones);
    CHECK_EQ(alc.nodes[0x14].pin_control, kHdaPinControlOut);
    CHECK_EQ(count_verbs(bus, 0, 0x14, kHdaVerbSetPinControl), 3u);
}

void skips_a_codec_without_an_audio_function_group() {
    FakeCodec modem;
    modem.address = 0;
    modem.first_function = 0x01;
    modem.function_count = 1;
    modem.nodes[0x01].function_type = 0x02;  // modem function group
    FakeCodec alc = alc268(1);

    FakeBus bus;
    bus.codecs[0] = &modem;
    bus.codecs[1] = &alc;
    u32 codec = 0;
    u32 group = 0;
    CHECK(hda_find_audio_codec(bus.verbs(), 0x3, codec, group));
    CHECK_EQ(codec, 1u);
    CHECK_EQ(group, 0x01u);
    CHECK_EQ(count_verbs(bus, 0, 0x01, kHdaVerbGetParameter), 1u);
    CHECK(has_verb(bus, 1, 0x01, kHdaVerbGetParameter));

    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), codec, group) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);
    CHECK_EQ(state.address, 1u);
    CHECK_EQ(state.vendor, kVendorIds);
    CHECK(state.has_speaker);
    CHECK_EQ(state.speaker.nodes[0], 0x14u);
}

void drives_a_single_output_codec() {
    FakeCodec qemu = qemu_output(0);
    FakeBus bus;
    bus.codecs[0] = &qemu;
    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), 0, 0x01) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);

    CHECK(state.has_speaker);
    CHECK(!state.has_headphone);
    CHECK(!state.headphone_sense);
    CHECK_EQ(state.speaker.nodes[0], 0x03u);
    CHECK_EQ(hda_path_converter(state.speaker), 0x02u);
    CHECK_EQ(qemu.nodes[0x03].pin_control, kHdaPinControlOut);

    const std::size_t before = bus.sent.size();
    CHECK(!hda_codec_poll_sense(state, bus.verbs()));
    CHECK_EQ(bus.sent.size(), before);
}

// A fixed internal speaker outranks a line out jack, wherever the pins sit
// in the node range.
FakeCodec line_out_and_speaker() {
    FakeCodec codec;
    codec.address = 0;
    codec.first_function = 0x01;
    codec.function_count = 1;
    FakeNode& afg = codec.nodes[0x01];
    afg.function_type = kHdaAudioFunctionGroup;
    afg.first_widget = 0x02;
    afg.widget_count = 0x18;
    afg.out_amp_caps = kAmpCaps;

    add_widget(codec, 0x02, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);
    add_widget(codec, 0x03, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);

    FakeNode& line_out = codec.nodes[0x14];
    line_out.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    line_out.pin_caps = kHdaPinOutput;
    line_out.config = kLineOutJack;
    connect(codec, 0x14, {0x02});

    FakeNode& speaker = codec.nodes[0x19];
    speaker.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    speaker.pin_caps = kHdaPinOutput;
    speaker.config = kFixedSpeaker;
    connect(codec, 0x19, {0x03});
    return codec;
}

void fixed_speaker_beats_a_line_out_jack() {
    FakeCodec codec = line_out_and_speaker();
    FakeBus bus;
    bus.codecs[0] = &codec;
    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), 0, 0x01) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);
    CHECK(state.has_speaker);
    CHECK(!state.has_headphone);
    CHECK_EQ(state.speaker.nodes[0], 0x19u);
    CHECK_EQ(hda_path_converter(state.speaker), 0x03u);
    CHECK_EQ(codec.nodes[0x19].pin_control, kHdaPinControlOut);
}

// With a single DAC and both pins behind one mixer, both paths take it.
FakeCodec shared_dac() {
    FakeCodec codec;
    codec.address = 0;
    codec.first_function = 0x01;
    codec.function_count = 1;
    FakeNode& afg = codec.nodes[0x01];
    afg.function_type = kHdaAudioFunctionGroup;
    afg.first_widget = 0x02;
    afg.widget_count = 0x14;
    afg.out_amp_caps = kAmpCaps;

    add_widget(codec, 0x02, kHdaWidgetOutput,
               kHdaWidgetOutAmp | kHdaWidgetOwnAmpCaps | kHdaWidgetPowerControl, kAmpCaps);
    add_widget(codec, 0x0c, kHdaWidgetMixer,
               kHdaWidgetInAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl, kAmpCaps);
    connect(codec, 0x0c, {0x02});

    FakeNode& speaker = codec.nodes[0x14];
    speaker.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    speaker.pin_caps = kHdaPinOutput;
    speaker.config = kFixedSpeaker;
    connect(codec, 0x14, {0x0c});

    FakeNode& headphone = codec.nodes[0x15];
    headphone.widget_caps =
        caps(kHdaWidgetPin, kHdaWidgetOutAmp | kHdaWidgetConnectionList | kHdaWidgetPowerControl);
    headphone.pin_caps = kHdaPinOutput | kHdaPinHeadphoneDrive | kHdaPinPresenceDetect;
    headphone.config = kHeadphoneJack;
    connect(codec, 0x15, {0x0c});
    return codec;
}

void shares_one_dac_when_there_is_only_one() {
    FakeCodec codec = shared_dac();
    FakeBus bus;
    bus.codecs[0] = &codec;
    HdaCodecState state;
    CHECK(hda_codec_begin(state, bus.verbs(), 0, 0x01) == nullptr);
    CHECK(hda_codec_setup(state, bus.verbs()) == nullptr);
    CHECK(state.has_speaker);
    CHECK(state.has_headphone);
    CHECK_EQ(hda_path_converter(state.speaker), 0x02u);
    CHECK_EQ(hda_path_converter(state.headphone), 0x02u);

    codec.nodes[0x15].present = true;
    CHECK(hda_codec_poll_sense(state, bus.verbs()));
    CHECK_EQ(codec.nodes[0x14].pin_control, 0u);
}

}

int main() {
    encodes_both_verb_forms();
    alc268_paths();
    sense_mutes_the_speaker();
    skips_a_codec_without_an_audio_function_group();
    drives_a_single_output_codec();
    fixed_speaker_beats_a_line_out_jack();
    shares_one_dac_when_there_is_only_one();
    return check::finish("test_hda_codec");
}
