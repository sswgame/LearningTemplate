#include "pch.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Core/Log/Logger.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    const utf8* getEnumName( const hashed_string& enumTypeFqn, int64 value )
    {
        const utf8* pName = findEnumName( enumTypeFqn, value );
        return pName != nullptr ? pName : EnumNameCache::kUnknownName;
    }

    const utf8* findEnumName( const hashed_string& enumTypeFqn, int64 value )
    {
        const TypeRegistry* const pRegistry = TypeRegistry::findBound();
        if ( pRegistry == nullptr )
            return nullptr;
        const EnumInfo* pInfo = pRegistry->findEnumByTypeFqn( enumTypeFqn );
        return pInfo != nullptr ? pInfo->valueToCString( value ) : nullptr;
    }

    const EnumeratorEditorMetadata& findEnumValueEditorMetadata( const EnumInfo* pInfo, int64 value )
    {
        if ( pInfo == nullptr || pInfo->isValidValue( value ) == false )
            return EnumeratorEditorMetadata::getDefault();
        return pInfo->findEnumeratorEditorMetadata( pInfo->getNameByValue( value ) );
    }

    const EnumInfo* EnumNameCache::find( const hashed_string& enumTypeFqn ) const
    {
        const TypeRegistry* const pRegistry = TypeRegistry::findBound();
        if ( pRegistry == nullptr )
            return nullptr;
        // 세대는 찾기 전에 읽는다. 찾는 사이 등록이나 해제가 끼면 옛 세대가 남아 다음 호출이 다시 찾는다.
        const uint32    generation = TypeRegistry::getGeneration();
        const EnumInfo* pCached    = nullptr;
        if ( _slot.tryGet( generation, pCached ) )
            return pCached;
        const EnumInfo* pInfo = pRegistry->findEnumByTypeFqn( enumTypeFqn );
        _slot.set( generation, pInfo );
        return pInfo;
    }

    void reportEnumInfoMissing( const hashed_string& enumTypeFqn )
    {
        const bool bBound = TypeRegistry::findBound() != nullptr;
        SW_LOG_ERROR_ID( "Reflection.EnumInfoMissing", "enum '%#' cannot read text - %#", enumTypeFqn.c_str(),
                         bBound ? "it has no ENUM() registration" : "this process has not bound engine services (TypeRegistry)" );
    }
} // namespace sw
