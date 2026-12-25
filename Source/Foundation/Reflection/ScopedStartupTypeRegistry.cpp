#include "pch.h"

#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ScopedStartupTypeRegistry::ScopedStartupTypeRegistry()
        : _typeRegistry{}
    {
        SubsystemSlot& slot = SubsystemSlotOf<TypeRegistry>::getSlot();
        if ( slot._pBound != nullptr )
            return;
        _typeRegistry = make_unique<TypeRegistry>();
        slot._pBound  = _typeRegistry.get();
    }

    ScopedStartupTypeRegistry::~ScopedStartupTypeRegistry()
    {
        if ( _typeRegistry != nullptr )
            SubsystemSlotOf<TypeRegistry>::getSlot()._pBound = nullptr;
    }
} // namespace sw
