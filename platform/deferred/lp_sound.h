//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// The part of the Casio Loopy sound backend the game code has to know about.
//

#ifndef __LP_SOUND_H__
#define __LP_SOUND_H__

// What the game is currently making a sound about. swsound.c sets this
// immediately before each request so the backend can give gunfire its own
// voice; everything else shares the melodic one. Sopwith's speaker interface
// carries only a frequency, and the frequencies overlap -- a falling plane
// passes through the machine gun's exactly once on its way down -- so the
// distinction cannot be recovered from the number alone.
#define SND_CLASS_TONE 0
#define SND_CLASS_SHOT 1

void Speaker_SetClass(int cls);

#endif
