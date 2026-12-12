#include "pch.h"

#include "Foundation/Reflection/ReflectValueBinding.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    const TypeInfo* ReflectValueFacts::findStructType() const
    {
        return _pType != nullptr && _pType->isPrimitive() == false ? _pType : nullptr;
    }

    ReflectValueFacts ReflectValueFacts::find( const hashed_string& name, const TypeRegistry& registry )
    {
        if ( name.empty() )
            return ReflectValueFacts{ nullptr, nullptr, ReflectBuiltinIndex::kNone };
        return ReflectValueFacts{ registry.findType( name ), registry.findEnum( name ), ReflectBuiltinInfo::findBuiltinIndex( name ) };
    }

    bool ReflectValueBinding::tryRead( const uint32 generation, const uint32 nameHash, ReflectValueFacts& outFacts ) const
    {
        Entry entry{};
        if ( _cell.tryRead( entry ) == false )
            return false;
        if ( entry._generation != generation || entry._nameHash != nameHash )
            return false;
        outFacts = entry._facts;
        return true;
    }

    void ReflectValueBinding::write( const uint32 generation, const uint32 nameHash, const ReflectValueFacts& facts ) const
    {
        // 쓰는 쪽이 겹치면 진 쪽은 쓰지 않는다 — 같은 세대의 같은 사실이라 이긴 쪽의 것과 같다.
        (void)_cell.tryWriteWithoutWaiting( Entry{ generation, nameHash, facts } );
    }

    ReflectValueFacts ReflectValueBinding::resolve( const hashed_string& name, const TypeRegistry& registry ) const
    {
        const uint32      generation = getTypeTableGeneration();
        const uint32      nameHash   = name.empty() ? 0u : name.getHash();
        ReflectValueFacts facts{ nullptr, nullptr, ReflectBuiltinIndex::kNone };
        if ( tryRead( generation, nameHash, facts ) )
            return facts;
        facts = ReflectValueFacts::find( name, registry );
        // 찾는 동안 세대가 올랐으면(다른 스레드의 등록) 묶지 않는다 — 다음 조회가 새 세대로 다시 찾는다.
        if ( getTypeTableGeneration() == generation )
            write( generation, nameHash, facts );
        return facts;
    }
} // namespace sw
