// MPayne3-nx (2026-12-15): the animation poses' inner loops, several bones at once (the same bits).
//
// THE GAME
//   Every animated character costs the animation workers (and, for a quarter of it, the main thread) three loops over its
//   bones; 10-14 % of a core in the nightclub and on the boat:
//     - sub_82CFA8B8 and sub_82CFBAD0 read a clip at a time: for every track a call of sub_82D4A090 (a quaternion) or
//       sub_82D49BD0 (a vector). Those read three or four channels, each at a frame and at the next one, and blend the
//       two. A quaternion whose fourth number is left out gets it back from the other three (two estimates with their
//       refinements), takes the shorter way and is made a unit again: one chain of about 230 cycles;
//     - sub_82D1A2C0 makes a pose from a skeleton's matrices: a quaternion from each (sub_825F94E0), or the position;
//     - sub_82CC6480 makes the matrices from the pose (sub_825F8018);
//     - sub_82D1BDB8 puts a scaled pose on top of another (1.3-3 % more): each of its quaternions is turned into an angle
//       and an axis (an arc cosine), the angle is scaled, and a sine and a cosine make a quaternion of it again
//       (sub_8248E3D0), which the pose's is multiplied by; every number goes through the guest's stack several times.
//
// THE CHANGE
//   - Quat reads a track's channels in registers (they went through the guest's stack, number by number) and puts them
//     into a batch; Flush does the arithmetic of up to eight tracks side by side: every number goes through the same
//     operations in the same order as before, with the port's own forms of the VMX estimates (renut_pch.h), so the bits
//     are the same. Vector does a vector track at once.
//   - FromMatrices and ToMatrices are the first loop (the one over a prepared list) of the other two functions, four
//     bones side by side. The original works out all four cases of a matrix and takes one; this takes the case first
//     and works out that one. A position that is read and written back unchanged is left alone.
//   - AddScaled is sub_82D1BDB8's loop, four quaternions side by side: the library's sine, cosine and arc cosine are
//     short rows of fused multiply-adds in doubles, done here in the same order with the same numbers (they are read and
//     compared once at the start), the product in fused singles as the recompiled code has it.
//
//   The fourth number of a vector track is whatever the stack holds (the original's own; nobody is known to use it):
//   the two words of it that a quaternion track leaves are written as the original writes them, so even that stays.
//   A scale or an offset that is a denormal, an infinity or a NaN and a channel of the kind 5 (variable-length keys
//   that this does not read) are declined: the original does that track.
//
// THE KEYS
//   mpayne3_pose_natives (true); in-run A/B 971. mpayne3_pose_add (true), AddScaled; in-run A/B 970.
//   mpayne3_pose_verify (false): the originals run as well and the results
//   are compared (the first mismatches and a count every 60 s in the log).
//   app/src/mpayne3_pose.cpp defines them; tools/mp3_patch_pose.py puts the calls into the four machine copies.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

struct PPCContext;

namespace mpayne3::pose {

constexpr uint32_t kBatch = 8;

using Guest = void (*)(PPCContext&, uint8_t*);  // a recompiled function (the originals; only the check calls them)

struct Quats {  // a clip's quaternion tracks that wait for their arithmetic (in the copy's frame)
  bool on, check;
  bool pending;   // the newest track's fourth number (left out) still has to go into the stack slot
  uint32_t n;     // tracks in the batch
  uint32_t slot;  // that slot's guest address
  uint32_t vectors, declined;
  uint32_t out[kBatch], omit[kBatch];
  float t[kBatch];
  float now[4][kBatch], next[4][kBatch];  // the numbers in the track's order, at the frame and at the next one
  // The check's: what the originals are called with, and what they should leave in the two stack words.
  Guest quat, vector;
  uint32_t r1, track[kBatch], frame[kBatch], words[kBatch][2];
};

struct Loop {  // sub_82D1A2C0's and sub_82CC6480's loop over a prepared list (AddScaled: list is the pose that is added)
  uint32_t self, list, kinds, offsets;
  int32_t count;
  bool check;
};

void Begin(uint8_t* base, Guest quat, Guest vector, Quats* q);
// True: the track is done (or waits in the batch). r1: the caller's stack pointer. False: the original has to do it.
bool Quat(PPCContext& ctx, uint8_t* base, uint32_t r1, uint32_t track, uint32_t out, uint32_t frame, float t, Quats* q);
bool Vector(PPCContext& ctx, uint8_t* base, uint32_t r1, uint32_t track, uint32_t out, uint32_t frame, float t,
            Quats* q);
void Flush(PPCContext& ctx, uint8_t* base, Quats* q);  // the arithmetic of the tracks that wait
void End(PPCContext& ctx, uint8_t* base, Quats* q);    // the same, at a clip's end
// True: the loop is done. False with 'check' set: the original runs, then LoopCheck compares.
bool FromMatrices(PPCContext& ctx, uint8_t* base, Loop* j);
bool ToMatrices(PPCContext& ctx, uint8_t* base, Loop* j);
void LoopCheck(uint8_t* base, bool to_matrices);
bool AddScaled(PPCContext& ctx, uint8_t* base, Loop* j, double weight);
void AddCheck(uint8_t* base);

}  // namespace mpayne3::pose
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
