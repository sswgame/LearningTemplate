#include "pch.h"

#include "Foundation/Reflection/ReflectValueBinding.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ReflectValueType ReflectValueTypeInfo::classify() const
    {
        if ( _builtinIndex != ReflectBuiltinIndex::kNone )
            return ReflectValueType::Builtin;
        if ( _pEnum != nullptr )
            return ReflectValueType::Enum;
        if ( _pType != nullptr && _pType->isStruct() )
            return ReflectValueType::Struct;
        if ( _pType != nullptr && _pType->_pValueOps != nullptr )
            return ReflectValueType::ValueOps;
        return _pStateValue != nullptr ? ReflectValueType::StateCodec : ReflectValueType::None;
    }

    const TypeInfo* ReflectValueTypeInfo::findStructType() const
    {
        return classify() == ReflectValueType::Struct ? _pType : nullptr;
    }

    ReflectValueTypeInfo ReflectValueTypeInfo::find( const hashed_string& name, const TypeRegistry& registry, const StateValueFunction pStateValue )
    {
        if ( name.empty() )
            return ReflectValueTypeInfo{ nullptr, nullptr, pStateValue, ReflectBuiltinIndex::kNone };
        return ReflectValueTypeInfo{ registry.findType( name ), registry.findEnum( name ), pStateValue, ReflectBuiltinInfo::findBuiltinIndex( name, registry ) };
    }

    bool ReflectValueBinding::tryRead( const uint32 generation, const uint32 nameHash, ReflectValueTypeInfo& outFacts ) const
    {
        Entry entry{};
        if ( _cell.tryRead( entry ) == false )
            return false;
        if ( entry._generation != generation || entry._nameHash != nameHash )
            return false;
        outFacts = entry._facts;
        return true;
    }

    void ReflectValueBinding::write( const uint32 generation, const uint32 nameHash, const ReflectValueTypeInfo& facts ) const
    {
        // 쓰는 쪽이 겹치면 진 쪽은 쓰지 않는다 — 같은 세대의 같은 사실이라 이긴 쪽의 것과 같다.
        (void)_cell.tryWrite( Entry{ generation, nameHash, facts } );
    }

    ReflectValueTypeInfo ReflectValueBinding::resolve( const hashed_string& name, const TypeRegistry& registry ) const
    {
        const uint32         generation = TypeTableGeneration::getCurrent();
        const uint32         nameHash   = name.empty() ? 0u : name.getHash();
        ReflectValueTypeInfo facts{ nullptr, nullptr, nullptr, ReflectBuiltinIndex::kNone };
        if ( tryRead( generation, nameHash, facts ) )
            return facts;
        facts = ReflectValueTypeInfo::find( name, registry, _pStateValue );
        // 찾는 동안 세대가 올랐으면(다른 스레드의 등록) 묶지 않는다 — 다음 조회가 새 세대로 다시 찾는다.
        if ( TypeTableGeneration::getCurrent() == generation )
            write( generation, nameHash, facts );
        return facts;
    }
} // namespace sw
