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

#pragma once

#include "hda.hpp"

// The codec side of the driver: finding the codec that carries an audio
// function group, walking its widget graph to a speaker and a headphone,
// configuring both paths and following the headphone jack. It reaches the
// codec only through HdaVerbs, so a host test can drive a fake codec.

namespace hombre {

// Verbs, parameters and widget capabilities of the High Definition Audio
// specification.
inline constexpr u32 kHdaVerbGetParameter = 0xF00;
inline constexpr u32 kHdaVerbGetConnectionEntry = 0xF02;
inline constexpr u32 kHdaVerbGetPinSense = 0xF09;
inline constexpr u32 kHdaVerbGetEapd = 0xF0C;
inline constexpr u32 kHdaVerbGetConfigDefault = 0xF1C;
inline constexpr u32 kHdaVerbSetConverterFormat = 0x2;
inline constexpr u32 kHdaVerbSetAmpGainMute = 0x3;
inline constexpr u32 kHdaVerbSetConnectionSelect = 0x701;
inline constexpr u32 kHdaVerbSetPowerState = 0x705;
inline constexpr u32 kHdaVerbSetChannelStreamId = 0x706;
inline constexpr u32 kHdaVerbSetPinControl = 0x707;
inline constexpr u32 kHdaVerbSetEapd = 0x70C;

inline constexpr u32 kHdaParamVendorId = 0x00;
inline constexpr u32 kHdaParamSubsystemId = 0x01;
inline constexpr u32 kHdaParamNodeCount = 0x04;
inline constexpr u32 kHdaParamFunctionType = 0x05;
inline constexpr u32 kHdaParamWidgetCaps = 0x09;
inline constexpr u32 kHdaParamPinCaps = 0x0C;
inline constexpr u32 kHdaParamInAmpCaps = 0x0D;
inline constexpr u32 kHdaParamConnectionLength = 0x0E;
inline constexpr u32 kHdaParamOutAmpCaps = 0x12;

inline constexpr u32 kHdaAudioFunctionGroup = 0x01;
inline constexpr u32 kHdaPowerD0 = 0;
inline constexpr u32 kHdaConnectionLongForm = 1u << 7;
inline constexpr u32 kHdaConnectionCountMask = 0x7F;

inline constexpr u32 kHdaWidgetTypeShift = 20;
inline constexpr u32 kHdaWidgetOutput = 0x0;
inline constexpr u32 kHdaWidgetMixer = 0x2;
inline constexpr u32 kHdaWidgetSelector = 0x3;
inline constexpr u32 kHdaWidgetPin = 0x4;
inline constexpr u32 kHdaWidgetInAmp = 1u << 1;
inline constexpr u32 kHdaWidgetOutAmp = 1u << 2;
inline constexpr u32 kHdaWidgetOwnAmpCaps = 1u << 3;
inline constexpr u32 kHdaWidgetConnectionList = 1u << 8;
inline constexpr u32 kHdaWidgetDigital = 1u << 9;
inline constexpr u32 kHdaWidgetPowerControl = 1u << 10;

inline constexpr u32 kHdaPinPresenceDetect = 1u << 2;
inline constexpr u32 kHdaPinHeadphoneDrive = 1u << 3;
inline constexpr u32 kHdaPinOutput = 1u << 4;
inline constexpr u32 kHdaPinEapd = 1u << 16;
inline constexpr u32 kHdaPinSensePresent = 1u << 31;
inline constexpr u32 kHdaPinControlOut = 1u << 6;
inline constexpr u32 kHdaPinControlHeadphone = 1u << 7;
inline constexpr u32 kHdaEapdEnable = 1u << 1;

inline constexpr u32 kHdaConfigPortShift = 30;
inline constexpr u32 kHdaConfigPortNone = 1;
inline constexpr u32 kHdaConfigPortFixed = 2;
inline constexpr u32 kHdaConfigPortBoth = 3;
inline constexpr u32 kHdaConfigDeviceShift = 20;
inline constexpr u32 kHdaDeviceLineOut = 0x0;
inline constexpr u32 kHdaDeviceSpeaker = 0x1;
inline constexpr u32 kHdaDeviceHeadphone = 0x2;

inline constexpr u32 kHdaMaxNodes = 128;
// A pin, at most three mixers or selectors, and the converter.
inline constexpr u32 kHdaMaxPathNodes = 5;

// The answer a codec has not given: no response at all, or one that the
// polling path has not collected yet. A real codec answer for the verbs the
// driver uses is never all ones.
inline constexpr u32 kHdaVerbPending = 0xFFFFFFFFu;

inline constexpr const char* kHdaErrorNoResponse = "codec does not respond";
inline constexpr const char* kHdaErrorNoAudioGroup = "codec has no audio function group";
inline constexpr const char* kHdaErrorNoOutputPath = "no output pin with a path to a converter";

// How the codec logic reaches the codec: one command per call, from the codec
// address and node with the 12-bit or 4-bit verb and its payload. A 4-bit
// verb is the one that fits in four bits; the standard 12-bit verbs start at
// 0xF00. The response, or kHdaVerbPending.
struct HdaVerbs {
    void* context;
    u32 (*send)(void* context, u32 codec, u32 node, u32 verb, u32 payload);
};

inline u32 hda_verb_send(const HdaVerbs& verbs, u32 codec, u32 node, u32 verb, u32 payload) {
    return verbs.send(verbs.context, codec, node, verb, payload);
}

constexpr u32 hda_encode_verb(u32 codec, u32 node, u32 verb, u32 payload) {
    return verb > 0xFu ? hda_verb(codec, node, verb, payload)
                       : hda_verb16(codec, node, verb, payload);
}

struct HdaPath {
    u32 nodes[kHdaMaxPathNodes] = {};
    // The index in the connection list of nodes[k] that leads to nodes[k + 1],
    // and how many connections nodes[k] has.
    u32 select[kHdaMaxPathNodes] = {};
    u32 choices[kHdaMaxPathNodes] = {};
    u32 length = 0;
    u32 pin_caps = 0;
};

constexpr u32 hda_path_converter(const HdaPath& path) {
    return path.nodes[path.length - 1];
}

struct HdaCodecState {
    u32 address = 0;
    u32 function_group = 0;
    u32 vendor = 0;
    u32 widgets_first = 0;
    u32 widgets_end = 0;
    u32 widget_caps[kHdaMaxNodes] = {};
    u32 out_amp_caps = 0;
    u32 in_amp_caps = 0;
    HdaPath speaker = {};
    HdaPath headphone = {};
    bool has_speaker = false;
    bool has_headphone = false;
    bool headphone_sense = false;
    bool headphones = false;
};

constexpr u32 hda_widget_type(u32 caps) {
    return (caps >> kHdaWidgetTypeShift) & 0xFu;
}

constexpr u32 hda_config_device(u32 config) {
    return (config >> kHdaConfigDeviceShift) & 0xFu;
}

constexpr u32 hda_config_port(u32 config) {
    return (config >> kHdaConfigPortShift) & 0x3u;
}

constexpr bool hda_pin_fixed(u32 config) {
    const u32 port = hda_config_port(config);
    return port == kHdaConfigPortFixed || port == kHdaConfigPortBoth;
}

// A fixed internal speaker is the speaker path when one exists; a speaker
// jack follows, and a line out stands in when the codec has no speaker.
constexpr u32 hda_speaker_rank(u32 config) {
    const bool fixed = hda_pin_fixed(config);
    if (hda_config_device(config) == kHdaDeviceSpeaker) {
        return fixed ? 4 : 3;
    }
    if (hda_config_device(config) == kHdaDeviceLineOut) {
        return fixed ? 1 : 2;
    }
    return 0;
}

// A headphone jack comes before the unusual fixed headphone.
constexpr u32 hda_headphone_rank(u32 config) {
    if (hda_config_device(config) != kHdaDeviceHeadphone) {
        return 0;
    }
    return hda_pin_fixed(config) ? 1 : 2;
}

inline u32 hda_parameter(const HdaVerbs& verbs, u32 codec, u32 node, u32 id) {
    return hda_verb_send(verbs, codec, node, kHdaVerbGetParameter, id);
}

inline bool hda_is_widget(const HdaCodecState& codec, u32 node) {
    return node >= codec.widgets_first && node < codec.widgets_end;
}

inline HdaConnections hda_connections(const HdaCodecState& codec, const HdaVerbs& verbs,
                                      u32 node) {
    HdaConnections list{};
    if ((codec.widget_caps[node] & kHdaWidgetConnectionList) == 0) {
        return list;
    }
    const u32 length = hda_parameter(verbs, codec.address, node, kHdaParamConnectionLength);
    if (length == kHdaVerbPending) {
        return list;
    }
    const bool long_form = (length & kHdaConnectionLongForm) != 0;
    const u32 per_response = long_form ? 2 : 4;
    const u32 count = length & kHdaConnectionCountMask;
    for (u32 i = 0; i < count; i += per_response) {
        const u32 left = count - i;
        hda_add_connections(
            list,
            hda_verb_send(verbs, codec.address, node, kHdaVerbGetConnectionEntry, i),
            left < per_response ? left : per_response, long_form);
    }
    return list;
}

constexpr bool hda_on_path(const HdaPath& path, u32 node) {
    for (u32 k = 0; k < path.length; ++k) {
        if (path.nodes[k] == node) {
            return true;
        }
    }
    return false;
}

// Extends `path` depth first from its last node through mixers and
// selectors until it ends at an analog Audio Output converter other than
// `avoid`.
inline bool hda_extend_path(const HdaCodecState& codec, const HdaVerbs& verbs, HdaPath& path,
                            u32 avoid) {
    const u32 last = path.length - 1;
    const HdaConnections list = hda_connections(codec, verbs, path.nodes[last]);
    path.choices[last] = list.count;
    for (u32 i = 0; i < list.count; ++i) {
        const u32 node = list.nodes[i];
        if (!hda_is_widget(codec, node) || hda_on_path(path, node)) {
            continue;
        }
        const u32 caps = codec.widget_caps[node];
        const u32 type = hda_widget_type(caps);
        path.select[last] = i;
        path.nodes[path.length++] = node;
        if (type == kHdaWidgetOutput && (caps & kHdaWidgetDigital) == 0 && node != avoid) {
            return true;
        }
        if ((type == kHdaWidgetMixer || type == kHdaWidgetSelector) &&
            path.length < kHdaMaxPathNodes && hda_extend_path(codec, verbs, path, avoid)) {
            return true;
        }
        --path.length;
    }
    return false;
}

inline bool hda_path_from_pin(const HdaCodecState& codec, const HdaVerbs& verbs, u32 pin,
                              u32 pin_caps, u32 avoid, HdaPath& path) {
    path = HdaPath{};
    path.nodes[0] = pin;
    path.length = 1;
    path.pin_caps = pin_caps;
    return hda_extend_path(codec, verbs, path, avoid);
}

// Picks the highest-ranked output pin that reaches a converter.
inline bool hda_find_path(const HdaCodecState& codec, const HdaVerbs& verbs, bool headphone,
                          HdaPath& found) {
    u32 best_rank = 0;
    for (u32 pin = codec.widgets_first; pin < codec.widgets_end; ++pin) {
        if (hda_widget_type(codec.widget_caps[pin]) != kHdaWidgetPin) {
            continue;
        }
        const u32 pin_caps = hda_parameter(verbs, codec.address, pin, kHdaParamPinCaps);
        if ((pin_caps & kHdaPinOutput) == 0) {
            continue;
        }
        const u32 config =
            hda_verb_send(verbs, codec.address, pin, kHdaVerbGetConfigDefault, 0);
        if (hda_config_port(config) == kHdaConfigPortNone) {
            continue;
        }
        const u32 rank = headphone ? hda_headphone_rank(config) : hda_speaker_rank(config);
        if (rank <= best_rank) {
            continue;
        }
        HdaPath path{};
        if (hda_path_from_pin(codec, verbs, pin, pin_caps, 0, path)) {
            found = path;
            best_rank = rank;
        }
    }
    return best_rank != 0;
}

inline u32 hda_amp_caps(const HdaCodecState& codec, const HdaVerbs& verbs, u32 node,
                        u32 parameter_id, u32 function_group_caps) {
    return (codec.widget_caps[node] & kHdaWidgetOwnAmpCaps) != 0
               ? hda_parameter(verbs, codec.address, node, parameter_id)
               : function_group_caps;
}

// Powers every widget on the path, unmutes its amplifiers at 0 dB and
// selects the next node where there is a choice, then enables the pin and
// sets the converter to the stream's format and tag. A mixer sums its
// inputs, so it gets no selection; a pin's input amplifier belongs to
// recording and is left alone.
inline void hda_configure_path(const HdaCodecState& codec, const HdaVerbs& verbs,
                               const HdaPath& path, bool headphone) {
    for (u32 k = 0; k < path.length; ++k) {
        const u32 node = path.nodes[k];
        const u32 caps = codec.widget_caps[node];
        const u32 type = hda_widget_type(caps);
        if ((caps & kHdaWidgetPowerControl) != 0) {
            hda_verb_send(verbs, codec.address, node, kHdaVerbSetPowerState, kHdaPowerD0);
        }
        if ((caps & kHdaWidgetOutAmp) != 0) {
            hda_verb_send(
                verbs, codec.address, node, kHdaVerbSetAmpGainMute,
                hda_amp_unmute(hda_amp_caps(codec, verbs, node, kHdaParamOutAmpCaps,
                                            codec.out_amp_caps),
                               true, 0));
        }
        if (k + 1 == path.length) {
            continue;
        }
        if (type != kHdaWidgetPin && (caps & kHdaWidgetInAmp) != 0) {
            hda_verb_send(
                verbs, codec.address, node, kHdaVerbSetAmpGainMute,
                hda_amp_unmute(hda_amp_caps(codec, verbs, node, kHdaParamInAmpCaps,
                                            codec.in_amp_caps),
                               false, path.select[k]));
        }
        if (type != kHdaWidgetMixer && path.choices[k] > 1) {
            hda_verb_send(verbs, codec.address, node, kHdaVerbSetConnectionSelect,
                          path.select[k]);
        }
    }
    const u32 pin = path.nodes[0];
    const u32 drive =
        headphone && (path.pin_caps & kHdaPinHeadphoneDrive) != 0 ? kHdaPinControlHeadphone : 0;
    hda_verb_send(verbs, codec.address, pin, kHdaVerbSetPinControl, kHdaPinControlOut | drive);
    if ((path.pin_caps & kHdaPinEapd) != 0) {
        hda_verb_send(verbs, codec.address, pin, kHdaVerbSetEapd,
                      hda_verb_send(verbs, codec.address, pin, kHdaVerbGetEapd, 0) |
                          kHdaEapdEnable);
    }
    const u32 converter = hda_path_converter(path);
    hda_verb_send(verbs, codec.address, converter, kHdaVerbSetConverterFormat, kHdaStreamFormat);
    hda_verb_send(verbs, codec.address, converter, kHdaVerbSetChannelStreamId,
                  static_cast<u32>(kHdaStreamTag) << 4);
}

// Walks the codecs the controller reported in address order and takes the
// first with an audio function group, which skips a modem codec that may sit
// at a lower address.
inline bool hda_find_audio_codec(const HdaVerbs& verbs, u16 codec_mask, u32& codec,
                                 u32& function_group) {
    for (u32 address = 0; address < 16; ++address) {
        if ((codec_mask & (1u << address)) == 0) {
            continue;
        }
        const u32 count = hda_parameter(verbs, address, 0, kHdaParamNodeCount);
        if (count == kHdaVerbPending) {
            continue;
        }
        const u32 first = (count >> 16) & 0xFFu;
        const u32 end = first + (count & 0xFFu);
        for (u32 node = first; node < end && node < kHdaMaxNodes; ++node) {
            const u32 type = hda_parameter(verbs, address, node, kHdaParamFunctionType);
            if (type == kHdaVerbPending) {
                break;
            }
            if ((type & 0xFFu) == kHdaAudioFunctionGroup) {
                codec = address;
                function_group = node;
                return true;
            }
        }
    }
    return false;
}

// Reads the ids and powers the function group; the caller lets it settle
// before hda_codec_setup walks the widgets.
inline const char* hda_codec_begin(HdaCodecState& codec, const HdaVerbs& verbs, u32 address,
                                   u32 function_group) {
    codec = HdaCodecState{};
    codec.address = address;
    codec.function_group = function_group;
    const u32 ids = hda_parameter(verbs, address, 0, kHdaParamVendorId);
    if (ids == kHdaVerbPending) {
        return kHdaErrorNoResponse;
    }
    codec.vendor = ids;
    hda_verb_send(verbs, address, function_group, kHdaVerbSetPowerState, kHdaPowerD0);
    return nullptr;
}

// Reads the widget graph and configures a speaker path and a headphone path.
// Each gets its own converter where the graph reaches two; otherwise they
// share one. Either pin without a path leaves the other alone.
inline const char* hda_codec_setup(HdaCodecState& codec, const HdaVerbs& verbs) {
    const u32 count =
        hda_parameter(verbs, codec.address, codec.function_group, kHdaParamNodeCount);
    if (count == kHdaVerbPending) {
        return kHdaErrorNoResponse;
    }
    codec.widgets_first = (count >> 16) & 0xFFu;
    const u32 end = codec.widgets_first + (count & 0xFFu);
    codec.widgets_end = end < kHdaMaxNodes ? end : kHdaMaxNodes;
    codec.out_amp_caps =
        hda_parameter(verbs, codec.address, codec.function_group, kHdaParamOutAmpCaps);
    codec.in_amp_caps =
        hda_parameter(verbs, codec.address, codec.function_group, kHdaParamInAmpCaps);
    if (codec.out_amp_caps == kHdaVerbPending || codec.in_amp_caps == kHdaVerbPending) {
        return kHdaErrorNoResponse;
    }
    for (u32 node = codec.widgets_first; node < codec.widgets_end; ++node) {
        codec.widget_caps[node] =
            hda_parameter(verbs, codec.address, node, kHdaParamWidgetCaps);
        if (codec.widget_caps[node] == kHdaVerbPending) {
            return kHdaErrorNoResponse;
        }
    }

    codec.has_speaker = hda_find_path(codec, verbs, false, codec.speaker);
    codec.has_headphone = hda_find_path(codec, verbs, true, codec.headphone);
    if (codec.has_speaker && codec.has_headphone &&
        hda_path_converter(codec.speaker) == hda_path_converter(codec.headphone)) {
        // Both pins reach the same converter by their first path; one of
        // them may have another path to a converter of its own.
        const u32 shared = hda_path_converter(codec.speaker);
        HdaPath separate{};
        if (hda_path_from_pin(codec, verbs, codec.headphone.nodes[0], codec.headphone.pin_caps,
                              shared, separate)) {
            codec.headphone = separate;
        } else if (hda_path_from_pin(codec, verbs, codec.speaker.nodes[0],
                                     codec.speaker.pin_caps, shared, separate)) {
            codec.speaker = separate;
        }
    }
    if (!codec.has_speaker && !codec.has_headphone) {
        return kHdaErrorNoOutputPath;
    }

    if (codec.has_speaker) {
        hda_configure_path(codec, verbs, codec.speaker, false);
    }
    if (codec.has_headphone) {
        hda_configure_path(codec, verbs, codec.headphone, true);
    }
    codec.headphone_sense =
        codec.has_headphone && (codec.headphone.pin_caps & kHdaPinPresenceDetect) != 0;
    return nullptr;
}

// Sends GET_PIN_SENSE to the headphone pin and, when the jack has changed,
// drives the speaker pin accordingly. False while the answer is pending or
// when the jack has not changed.
inline bool hda_codec_poll_sense(HdaCodecState& codec, const HdaVerbs& verbs) {
    if (!codec.has_headphone || !codec.headphone_sense) {
        return false;
    }
    const u32 response =
        hda_verb_send(verbs, codec.address, codec.headphone.nodes[0], kHdaVerbGetPinSense, 0);
    if (response == kHdaVerbPending) {
        return false;
    }
    const bool plugged = (response & kHdaPinSensePresent) != 0;
    if (plugged == codec.headphones) {
        return false;
    }
    codec.headphones = plugged;
    if (codec.has_speaker) {
        hda_verb_send(verbs, codec.address, codec.speaker.nodes[0], kHdaVerbSetPinControl,
                      plugged ? 0 : kHdaPinControlOut);
    }
    return true;
}

}
