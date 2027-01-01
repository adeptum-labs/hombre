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

// Host only: writes the test disk the boot check mounts.
//
//   mkdisk <out.dms> <version.hunk> <hombretest.hunk> <mousetest.hunk> <tasktest.hunk>
//          <timertest.hunk> <loadwb.hunk> <wbtest.hunk> <cgxtest.hunk>
//          <spintest.hunk> <crashtest.hunk> <inputtest.hunk> <mpbusy.hunk>
//          <mpstress.hunk> <manytest.hunk> <copperbars.hunk> <smctest.hunk>
//          <spritetest.hunk> <cpu020test.hunk> <sockettest.hunk> <screentest.hunk>
//          <ciatest.hunk> <holetest.hunk> <chiptest.hunk> <blittest.hunk>
//          <beamtest.hunk> <splittest.hunk> <audiotest.hunk> <bcpltest.hunk>
//          <tracktest.hunk> <alerttest.hunk> <fasttest.hunk> <hightest.hunk>
//          <privtest.hunk> <wbtask.hunk> <directdraw.hunk> <ssptest.hunk>
//          <vblwait.hunk> <pacetest.hunk> <copperirq.hunk> <loftest.hunk>
//          <speedtest.hunk> <joytest.hunk> <viewtest.hunk> <clocktest.hunk>
//          <cpu040test.hunk> <reactiontest.hunk> <formtest.hunk> <delay.hunk>
//          <ucoptest.hunk> <ucopfull.hunk> <ucopdeep.hunk> <lacedtest.hunk>
//          <dualtest.hunk>
//
// With --slow before <out.dms>, S/Startup-Sequence runs C:Delay first so the
// boot check can type keys while the boot waits.
//
// The disk is an OFS volume named HombreTest, packed as a DMS archive with
// SIMPLE tracks. It holds S/Startup-Sequence, S/EndTest (a script that
// runs C:crashtest, then C:timertest), S/EndParent (a script that runs
// S/EndChild, which ends the shell), S/Nest1 to S/Nest6 (scripts that each
// run the next), S/Endless and S/Redirected (scripts that run themselves
// without end, the second with its output redirected), S/QuitOuter, S/QuitFile
// and S/QuitText (scripts that run S/QuitInner, which quits, through
// S/QuitMiddle, with its output redirected and in backquotes), S/BreakOuter
// (a script that runs S/BreakInner, which runs until Ctrl+D), C/Echo, Hello and
// the test hunk files, as C/Version, LIBS/hombretest.library, C/mousetest,
// C/tasktest, C/timertest, C/LoadWB, C/cgxtest, C/spintest, C/crashtest,
// C/inputtest, C/mpbusy, C/mpstress, C/manytest, C/copperbars, C/smctest, C/spritetest,
// C/cpu020test, C/sockettest, C/screentest, C/ciatest, C/holetest,
// C/chiptest, C/blittest, C/beamtest, C/splittest, C/audiotest,
// C/bcpltest, C/tracktest, C/alerttest, C/fasttest, C/hightest,
// C/privtest, C/wbtask, C/directdraw, C/ssptest, C/vblwait, C/pacetest,
// C/copperirq, C/loftest, C/speedtest, C/joytest, C/viewtest, C/clocktest,
// C/cpu040test, C/reactiontest, C/formtest, C/delay, C/ucoptest, C/ucopfull,
// C/ucopdeep, C/lacedtest and C/dualtest, and wbtest with its
// icon in WBStartup, which SYS: names.
// The output depends on nothing but this source and the hunk files, so
// two runs give identical files.

#include "dms.hpp"
#include "dms_writer.hpp"
#include "ofs_writer.hpp"

#include <cstdio>
#include <exception>
#include <string>
#include <vector>

using namespace hombre;

namespace {

constexpr u16 kSimple = 1;
constexpr u16 kDdTrackBytes = 11264;  // 11 sectors of 512 bytes, two sides
constexpr usize kEchoBytes = 600;
constexpr char kStartup[] = "Echo \"Hombre test startup\"\nC:Version\n";
constexpr char kSlowStartup[] = "Echo \"Hombre slow startup\"\nC:Delay\nC:Version\n";

std::vector<u8> text(const std::string& s) {
    return std::vector<u8>(s.begin(), s.end());
}

// The DiskObject of the wbtest icon: a tool with a two-plane image, no
// default tool and no position of its own, so the Workbench lays it out.
std::vector<u8> wbtest_info() {
    std::vector<u8> bytes;
    auto word = [&](u32 v) {
        bytes.push_back(static_cast<u8>(v >> 8));
        bytes.push_back(static_cast<u8>(v));
    };
    auto longv = [&](u32 v) {
        word(v >> 16);
        word(v);
    };
    constexpr u32 kImageWidth = 32;
    constexpr u32 kImageHeight = 12;
    constexpr u32 kDepth = 2;
    word(0xE310);  // do_Magic
    word(1);       // do_Version
    // do_Gadget
    longv(0);  // NextGadget
    word(0);   // LeftEdge
    word(0);   // TopEdge
    word(kImageWidth);
    word(kImageHeight);
    word(0);  // Flags
    word(1);  // Activation: RELVERIFY
    word(1);  // GadgetType: BOOLGADGET
    longv(1);  // GadgetRender
    longv(0);  // SelectRender
    longv(0);  // GadgetText
    longv(0);  // MutualExclude
    longv(0);  // SpecialInfo
    word(0);   // GadgetID
    longv(1);  // UserData: WB_DISKREVISION 1
    bytes.push_back(3);  // do_Type: WBTOOL
    bytes.push_back(0);  // do_Pad
    longv(0);            // do_DefaultTool
    longv(0);            // do_ToolTypes
    longv(0x80000000);   // do_CurrentX: NO_ICON_POSITION
    longv(0x80000000);   // do_CurrentY: NO_ICON_POSITION
    longv(0);            // do_DrawerData
    longv(0);            // do_ToolWindow
    longv(4096);         // do_StackSize
    // The render Image and its plane data, rows top to bottom per plane.
    word(0);  // LeftEdge
    word(0);  // TopEdge
    word(kImageWidth);
    word(kImageHeight);
    word(kDepth);
    longv(1);         // ImageData
    bytes.push_back(3);  // PlanePick
    bytes.push_back(0);  // PlaneOnOff
    longv(0);            // NextImage
    const u32 row_bytes = (kImageWidth + 15) / 16 * 2;
    for (u32 plane = 0; plane < kDepth; ++plane) {
        for (u32 row = 0; row < kImageHeight; ++row) {
            for (u32 column = 0; column < row_bytes; ++column) {
                bytes.push_back(static_cast<u8>((row * 7 + column * 13 + plane * 29) & 0xFF));
            }
        }
    }
    return bytes;
}

std::vector<AdfFile> test_files(const std::vector<u8>& version, const std::vector<u8>& library,
                                const std::vector<u8>& mousetest,
                                const std::vector<u8>& tasktest,
                                const std::vector<u8>& timertest,
                                const std::vector<u8>& loadwb,
                                const std::vector<u8>& wbtest,
                                const std::vector<u8>& cgxtest,
                                const std::vector<u8>& spintest,
                                const std::vector<u8>& crashtest,
                                const std::vector<u8>& inputtest,
                                const std::vector<u8>& mpbusy,
                                const std::vector<u8>& mpstress,
                                const std::vector<u8>& manytest,
                                const std::vector<u8>& copperbars,
                                const std::vector<u8>& smctest,
                                const std::vector<u8>& spritetest,
                                const std::vector<u8>& cpu020test,
                                const std::vector<u8>& sockettest,
                                const std::vector<u8>& screentest,
                                const std::vector<u8>& ciatest,
                                const std::vector<u8>& holetest,
                                const std::vector<u8>& chiptest,
                                const std::vector<u8>& blittest,
                                const std::vector<u8>& beamtest,
                                const std::vector<u8>& splittest,
                                const std::vector<u8>& audiotest,
                                const std::vector<u8>& bcpltest,
                                const std::vector<u8>& tracktest,
                                const std::vector<u8>& alerttest,
                                const std::vector<u8>& fasttest,
                                const std::vector<u8>& hightest,
                                const std::vector<u8>& privtest,
                                const std::vector<u8>& wbtask,
                                const std::vector<u8>& directdraw,
                                const std::vector<u8>& ssptest,
                                const std::vector<u8>& vblwait,
                                const std::vector<u8>& pacetest,
                                const std::vector<u8>& copperirq,
                                const std::vector<u8>& loftest,
                                const std::vector<u8>& speedtest,
                                const std::vector<u8>& joytest,
                                const std::vector<u8>& viewtest,
                                const std::vector<u8>& clocktest,
                                const std::vector<u8>& cpu040test,
                                const std::vector<u8>& reactiontest,
                                const std::vector<u8>& formtest,
                                const std::vector<u8>& delay,
                                const std::vector<u8>& ucoptest,
                                const std::vector<u8>& ucopfull,
                                const std::vector<u8>& ucopdeep,
                                const std::vector<u8>& lacedtest,
                                const std::vector<u8>& dualtest,
                                const char* startup) {
    std::vector<u8> echo(kEchoBytes);
    for (usize i = 0; i < echo.size(); ++i) {
        // A repeating run A..Z that shows where a block boundary was crossed.
        echo[i] = static_cast<u8>('A' + i % 26);
    }
    return {
        {"S/Startup-Sequence", text(startup)},
        {"C/Echo", echo},
        {"Hello", text("Hello from the Hombre test disk.\n")},
        {"S/EndTest", text("C:crashtest\nC:timertest\n")},
        {"S/Shell-Startup", text(".key ignored/A\nAlias greet Echo startup-[]\n")},
        {"S/ArgTest", text(".key name/A,greeting\n.def greeting hello\n"
                           "Echo \"<greeting>, <name> <$$> <x$nobody>\"\n")},
        {"S/EndParent", text("Echo before-end\nExecute S:EndChild\nEcho after-parent\n")},
        {"S/EndChild", text("EndCLI\nEcho after-child\n")},
        {"S/Nest1", text("Execute S:Nest2\nEcho nest-back\n")},
        {"S/Nest2", text("Execute S:Nest3\nEcho 2\n")},
        {"S/Nest3", text("Execute S:Nest4\nEcho 3\n")},
        {"S/Nest4", text("Execute S:Nest5\nEcho 4\n")},
        {"S/Nest5", text("Execute S:Nest6\nEcho 5\n")},
        {"S/Nest6", text("Echo nest-bottom\n")},
        {"S/Endless", text("Execute S:Endless\nEcho endless-back\n" +
                           std::string(16000, ';') + "\n")},
        {"S/Redirected", text("C:Version\nExecute >NIL: S:Redirected\n")},
        {"S/QuitOuter", text("Execute S:QuitMiddle\nEcho after-quit\n")},
        {"S/QuitMiddle", text("Execute S:QuitInner 5\nEcho after-quit\n")},
        {"S/QuitInner", text(".key code/A\nQUIT <code>\nEcho after-quit\n")},
        {"S/QuitFile", text("Execute >NIL: S:QuitInner 6\nEcho after-quit\n")},
        {"S/QuitText", text("Echo after-quit `Execute S:QuitInner 7`\nEcho after-quit\n")},
        {"S/BreakOuter", text("Execute S:BreakInner\nEcho after-break\n")},
        {"S/BreakInner", text("Echo before-break\nLAB again\nSKIP again BACK\n")},
        {"C/Version", version},
        {"LIBS/hombretest.library", library},
        {"C/mousetest", mousetest},
        {"C/tasktest", tasktest},
        {"C/timertest", timertest},
        {"C/LoadWB", loadwb},
        {"C/cgxtest", cgxtest},
        {"C/spintest", spintest},
        {"C/crashtest", crashtest},
        {"C/inputtest", inputtest},
        {"C/mpbusy", mpbusy},
        {"C/mpstress", mpstress},
        {"C/manytest", manytest},
        {"C/copperbars", copperbars},
        {"C/smctest", smctest},
        {"C/spritetest", spritetest},
        {"C/cpu020test", cpu020test},
        {"C/sockettest", sockettest},
        {"C/screentest", screentest},
        {"C/ciatest", ciatest},
        {"C/holetest", holetest},
        {"C/chiptest", chiptest},
        {"C/blittest", blittest},
        {"C/beamtest", beamtest},
        {"C/splittest", splittest},
        {"C/audiotest", audiotest},
        {"C/bcpltest", bcpltest},
        {"C/tracktest", tracktest},
        {"C/alerttest", alerttest},
        {"C/fasttest", fasttest},
        {"C/hightest", hightest},
        {"C/privtest", privtest},
        {"C/wbtask", wbtask},
        {"C/directdraw", directdraw},
        {"C/ssptest", ssptest},
        {"C/vblwait", vblwait},
        {"C/pacetest", pacetest},
        {"C/copperirq", copperirq},
        {"C/loftest", loftest},
        {"C/speedtest", speedtest},
        {"C/joytest", joytest},
        {"C/viewtest", viewtest},
        {"C/clocktest", clocktest},
        {"C/cpu040test", cpu040test},
        {"C/reactiontest", reactiontest},
        {"C/formtest", formtest},
        {"C/Delay", delay},
        {"C/ucoptest", ucoptest},
        {"C/ucopfull", ucopfull},
        {"C/ucopdeep", ucopdeep},
        {"C/lacedtest", lacedtest},
        {"C/dualtest", dualtest},
        {"WBStartup/wbtest", wbtest},
        {"WBStartup/wbtest.info", wbtest_info()},
    };
}

bool read_file(const char* path, std::vector<u8>& data) {
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        std::perror(path);
        return false;
    }
    u8 chunk[4096];
    usize got = 0;
    while ((got = std::fread(chunk, 1, sizeof chunk, f)) > 0) {
        data.insert(data.end(), chunk, chunk + got);
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) {
        std::fprintf(stderr, "mkdisk: cannot read %s\n", path);
    }
    return ok;
}

bool write_file(const char* path, const std::vector<u8>& data) {
    std::FILE* f = std::fopen(path, "wb");
    if (f == nullptr) {
        std::perror(path);
        return false;
    }
    const bool wrote = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    const bool flushed = std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!(wrote && flushed && closed)) {
        std::fprintf(stderr, "mkdisk: cannot write %s\n", path);
        std::remove(path);
        return false;
    }
    return true;
}

std::vector<u8> second_disk_adf() {
    return build_adf(
        "HombreTwo", false, {{"S/Startup-Sequence", text("Echo \"Hombre second startup\"\n")}});
}

}  // namespace

// A second, smaller test disk, told apart from the first by its volume name
// and its startup line: it checks that a disk put in DF0: from the monitor
// is the one that boots after a restart.
int write_second_disk(const char* out) {
    try {
        const std::vector<u8> adf = second_disk_adf();
        const std::vector<u8> dms = build_dms(adf, kSimple, kDdTrackBytes);
        return write_file(out, dms) ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mkdisk: %s\n", e.what());
        return 1;
    }
}

// The second disk with track 0 replaced by the error filler DMS archives
// hold for a track the archiver could not read.
int write_no_track_zero_disk(const char* out) {
    try {
        std::vector<u8> adf = second_disk_adf();
        constexpr char kFiller[] = "DMS!!ERR";
        for (usize i = 0; i < kDdTrackBytes; ++i) {
            adf[i] = static_cast<u8>(kFiller[i % 8]);
        }
        const std::vector<u8> dms = build_dms(adf, kSimple, kDdTrackBytes);
        return write_file(out, dms) ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mkdisk: %s\n", e.what());
        return 1;
    }
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--second") {
        return write_second_disk(argv[2]);
    }
    if (argc == 3 && std::string(argv[1]) == "--no-track-zero") {
        return write_no_track_zero_disk(argv[2]);
    }
    const bool slow = argc > 1 && std::string(argv[1]) == "--slow";
    if (slow) {
        ++argv;
        --argc;
    }
    if (argc != 55) {
        std::fprintf(stderr,
                     "usage: mkdisk --second <out.dms>\n"
                     "       mkdisk --no-track-zero <out.dms>\n"
                     "       mkdisk [--slow] <out.dms> <version.hunk> <hombretest.hunk>"
                     " <mousetest.hunk>"
                     " <tasktest.hunk> <timertest.hunk> <loadwb.hunk> <wbtest.hunk>"
                     " <cgxtest.hunk> <spintest.hunk> <crashtest.hunk> <inputtest.hunk>"
                     " <mpbusy.hunk> <mpstress.hunk> <manytest.hunk> <copperbars.hunk>"
                     " <smctest.hunk> <spritetest.hunk> <cpu020test.hunk> <sockettest.hunk>"
                     " <screentest.hunk> <ciatest.hunk> <holetest.hunk> <chiptest.hunk>"
                     " <blittest.hunk> <beamtest.hunk> <splittest.hunk>"
                     " <audiotest.hunk> <bcpltest.hunk> <tracktest.hunk>"
                     " <alerttest.hunk> <fasttest.hunk> <hightest.hunk>"
                     " <privtest.hunk> <wbtask.hunk> <directdraw.hunk> <ssptest.hunk>"
                     " <vblwait.hunk> <pacetest.hunk> <copperirq.hunk> <loftest.hunk>"
                     " <speedtest.hunk> <joytest.hunk> <viewtest.hunk> <clocktest.hunk>"
                     " <cpu040test.hunk> <reactiontest.hunk> <formtest.hunk>"
                     " <delay.hunk> <ucoptest.hunk> <ucopfull.hunk> <ucopdeep.hunk>"
                     " <lacedtest.hunk> <dualtest.hunk>\n");
        return 2;
    }
    std::vector<u8> version;
    std::vector<u8> library;
    std::vector<u8> mousetest;
    std::vector<u8> tasktest;
    std::vector<u8> timertest;
    std::vector<u8> loadwb;
    std::vector<u8> wbtest;
    std::vector<u8> cgxtest;
    std::vector<u8> spintest;
    std::vector<u8> crashtest;
    std::vector<u8> inputtest;
    std::vector<u8> mpbusy;
    std::vector<u8> mpstress;
    std::vector<u8> manytest;
    std::vector<u8> copperbars;
    std::vector<u8> smctest;
    std::vector<u8> spritetest;
    std::vector<u8> cpu020test;
    std::vector<u8> sockettest;
    std::vector<u8> screentest;
    std::vector<u8> ciatest;
    std::vector<u8> holetest;
    std::vector<u8> chiptest;
    std::vector<u8> blittest;
    std::vector<u8> beamtest;
    std::vector<u8> splittest;
    std::vector<u8> audiotest;
    std::vector<u8> bcpltest;
    std::vector<u8> tracktest;
    std::vector<u8> alerttest;
    std::vector<u8> fasttest;
    std::vector<u8> hightest;
    std::vector<u8> privtest;
    std::vector<u8> wbtask;
    std::vector<u8> directdraw;
    std::vector<u8> ssptest;
    std::vector<u8> vblwait;
    std::vector<u8> pacetest;
    std::vector<u8> copperirq;
    std::vector<u8> loftest;
    std::vector<u8> speedtest;
    std::vector<u8> joytest;
    std::vector<u8> viewtest;
    std::vector<u8> clocktest;
    std::vector<u8> cpu040test;
    std::vector<u8> reactiontest;
    std::vector<u8> formtest;
    std::vector<u8> delay;
    std::vector<u8> ucoptest;
    std::vector<u8> ucopfull;
    std::vector<u8> ucopdeep;
    std::vector<u8> lacedtest;
    std::vector<u8> dualtest;
    if (!read_file(argv[2], version) || !read_file(argv[3], library) ||
        !read_file(argv[4], mousetest) || !read_file(argv[5], tasktest) ||
        !read_file(argv[6], timertest) || !read_file(argv[7], loadwb) ||
        !read_file(argv[8], wbtest) || !read_file(argv[9], cgxtest) ||
        !read_file(argv[10], spintest) || !read_file(argv[11], crashtest) ||
        !read_file(argv[12], inputtest) || !read_file(argv[13], mpbusy) ||
        !read_file(argv[14], mpstress) || !read_file(argv[15], manytest) ||
        !read_file(argv[16], copperbars) || !read_file(argv[17], smctest) ||
        !read_file(argv[18], spritetest) || !read_file(argv[19], cpu020test) ||
        !read_file(argv[20], sockettest) || !read_file(argv[21], screentest) ||
        !read_file(argv[22], ciatest) || !read_file(argv[23], holetest) ||
        !read_file(argv[24], chiptest) || !read_file(argv[25], blittest) ||
        !read_file(argv[26], beamtest) || !read_file(argv[27], splittest) ||
        !read_file(argv[28], audiotest) || !read_file(argv[29], bcpltest) ||
        !read_file(argv[30], tracktest) || !read_file(argv[31], alerttest) ||
        !read_file(argv[32], fasttest) || !read_file(argv[33], hightest) ||
        !read_file(argv[34], privtest) || !read_file(argv[35], wbtask) ||
        !read_file(argv[36], directdraw) || !read_file(argv[37], ssptest) ||
        !read_file(argv[38], vblwait) || !read_file(argv[39], pacetest) ||
        !read_file(argv[40], copperirq) || !read_file(argv[41], loftest) ||
        !read_file(argv[42], speedtest) || !read_file(argv[43], joytest) ||
        !read_file(argv[44], viewtest) || !read_file(argv[45], clocktest) ||
        !read_file(argv[46], cpu040test) || !read_file(argv[47], reactiontest) ||
        !read_file(argv[48], formtest) || !read_file(argv[49], delay) ||
        !read_file(argv[50], ucoptest) || !read_file(argv[51], ucopfull) ||
        !read_file(argv[52], ucopdeep) || !read_file(argv[53], lacedtest) ||
        !read_file(argv[54], dualtest)) {
        return 1;
    }
    try {
        const std::vector<u8> adf =
            build_adf("HombreTest", false,
                      test_files(version, library, mousetest, tasktest, timertest, loadwb,
                                 wbtest, cgxtest, spintest, crashtest, inputtest, mpbusy,
                                 mpstress, manytest, copperbars,
                                 smctest, spritetest, cpu020test, sockettest, screentest,
                                 ciatest, holetest, chiptest, blittest, beamtest,
                                 splittest, audiotest, bcpltest, tracktest, alerttest,
                                 fasttest, hightest, privtest, wbtask, directdraw,
                                 ssptest, vblwait, pacetest, copperirq, loftest, speedtest,
                                 joytest, viewtest, clocktest, cpu040test, reactiontest,
                                 formtest, delay, ucoptest, ucopfull, ucopdeep, lacedtest,
                                 dualtest, slow ? kSlowStartup : kStartup));
        const std::vector<u8> dms = build_dms(adf, kSimple, kDdTrackBytes);
        return write_file(argv[1], dms) ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mkdisk: %s\n", e.what());
        return 1;
    }
}
