| The Hombre Operating System.
| Copyright © 2026 Adam Waldenberg and Adeptum AB.
|
| SPDX-License-Identifier: GPL-3.0-or-later
|
| This program is free software: you can redistribute it and/or modify
| it under the terms of the GNU General Public License as published by
| the Free Software Foundation, either version 3 of the License, or
| (at your option) any later version.
|
| This program is distributed in the hope that it will be useful,
| but WITHOUT ANY WARRANTY; without even the implied warranty of
| MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
| GNU General Public License for more details.
|
| You should have received a copy of the GNU General Public License
| along with this program.  If not, see <https://www.gnu.org/licenses/>.
|
| Website: https://www.adeptum.se
| Contact: info@adeptum.se

| Code that patches itself and runs the patch, as a game does without a
| CacheClearU: each of eight passes computes a branch displacement from k,
| stores it over the displacement word of the bra.w below, patch+2, and takes
| that branch in the same basic block, into a run of addq.l #1,%d1. Each addq
| is two bytes, so a displacement of two more skips one of them, and the count
| says where the branch went. A system that runs the translation it made on
| the first pass takes the first pass's branch every time.
|
| The bra.w's displacement is relative to its address plus two, so the run
| begins at displacement run-patch-2, which is 2: the bra.w is four bytes.
|
| Returns 0 when every pass counted right, or 20.

        .set    PASSES, 8
        .set    RUN, 16
        .set    RETURN_FAIL, 20

        .text
        .globl  _start

| D1 = the addqs this pass ran, D2 = k, D3 = the passes done.
_start:
        movem.l %d1-%d3/%a0,-(%sp)
        moveq   #0,%d2
        moveq   #0,%d3

pass:
        moveq   #0,%d1
        move.w  #(run-patch-2),%d0
        add.w   %d2,%d0
        add.w   %d2,%d0                 | two bytes an addq: k of them are skipped
        lea     patch+2(%pc),%a0
        move.w  %d0,(%a0)               | the displacement of the bra.w below
patch:
        bra.w   run

run:
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1
        addq.l  #1,%d1

        move.w  #RUN,%d0
        sub.w   %d2,%d0                 | the count the landing point gives
        cmp.w   %d0,%d1
        bne.s   failed
        addq.w  #1,%d2
        addq.w  #1,%d3
        cmp.w   #PASSES,%d3
        blt.s   pass
        moveq   #0,%d0
        bra.s   done

failed:
        moveq   #RETURN_FAIL,%d0

done:
        movem.l (%sp)+,%d1-%d3/%a0
        rts
