/*
This file is part of Darling.

Copyright (C) 2020 Lubos Dolezel

Darling is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Darling is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef _AT_AUDIO_COMPONENT_VALIDATION_H
#define _AT_AUDIO_COMPONENT_VALIDATION_H
#include <AudioToolbox/AudioComponent.h>
#include <string>

// Exercises a component in this process: opens it, checks its properties, parameters
// and state, renders and closes it again, several times over. `report`, when given,
// is called with one line per test.
__attribute__((visibility("hidden")))
AudioComponentValidationResult ValidateAudioUnit(AudioComponent component, void (*report)(bool passed, const char* line));

// Runs /usr/bin/auval on a component of an installed bundle, so that neither a crash nor
// a hang of the plug-in reaches the caller. Results are remembered per bundle version.
__attribute__((visibility("hidden")))
AudioComponentValidationResult ValidateInChildProcess(const AudioComponentDescription& desc, const std::string& bundlePath, double timeout, bool force);

#endif
