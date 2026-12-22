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

#ifndef _COMPONENT_DISPATCH_H
#define _COMPONENT_DISPATCH_H
#include "AudioComponentManager.h"
#include <CarbonCore/Components.h>
#include <CarbonCore/MacErrors.h>
#include <string.h>

// Component Manager parameters are pointer-sized slots, in order on 64-bit and in
// reverse on 32-bit. Values keep their own representation, floating point included.
template <typename T>
inline long componentParam(T value)
{
    long slot = 0;
    static_assert(sizeof(T) <= sizeof(long));
    memcpy(&slot, &value, sizeof(T));
    return slot;
}

template <typename ...Args>
OSStatus dispatchCall(AudioComponentInstance inUnit, SInt16 sel, Args... args)
{
    if (AudioComponentManager::isOurInstance(inUnit))
    {
        AudioComponentPlugInInterface* iface = AudioComponentManager::instanceInterface(inUnit);
        if (!iface)
            return badComponentInstance;

        // The plug-in's method has a fixed prototype. Calling it through the variadic
        // type would promote float arguments to double.
        AudioComponentMethod method = iface->Lookup(sel);
        if (!method)
            return badComponentSelector;
        return reinterpret_cast<OSStatus (*)(void*, Args...)>(method)(iface, args...);
    }

    if (!inUnit)
        return badComponentInstance;

    constexpr size_t totalArgs = sizeof...(Args) + 1;
    const long values[totalArgs] = { componentParam(inUnit), componentParam(args)... };
    alignas(ComponentParameters) char storage[sizeof(ComponentParameters) + totalArgs * sizeof(long)];
    ComponentParameters* cp = reinterpret_cast<ComponentParameters*>(storage);

    for (size_t i = 0; i < totalArgs; i++)
    {
#if __LP64__
        cp->params[i] = values[i];
#else
        cp->params[totalArgs - i - 1] = values[i];
#endif
    }
    cp->paramSize = totalArgs * sizeof(long);
    cp->what = sel;
    cp->flags = 0;
    return CallComponentDispatch(cp);
}

#endif
