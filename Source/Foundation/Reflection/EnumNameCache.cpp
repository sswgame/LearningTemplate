#include "pch.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Core/Log/Logger.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    const utf8* EnumNameCache::findEnumName( const hashed_string& enumTypeFullyQualifiedName, int64 value )
    {
        const EnumInfo* const pInfo = EnumNameCache{}.find( enumTypeFullyQualifiedName ); // 형식을 실행 중에만 알아 남겨 둘 칸이 없다
        return pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
    }

    const EnumeratorEditorMetadata& EnumNameCache::findEnumValueEditorMetadata( const EnumInfo* pInfo, int64 value )
    {
        if ( pInfo == nullptr || pInfo->isValidValue( value ) == false )
            return EnumeratorEditorMetadata::getDefault();
        return pInfo->findEnumeratorEditorMetadata( pInfo->getNameByValue( value ) );
    }

    const EnumInfo* EnumNameCache::find( const hashed_string& enumTypeFullyQualifiedName ) const
    {
        const TypeRegistry* const pRegistry = TypeRegistry::findBound();
        if ( pRegistry == nullptr )
            return nullptr;
        // 세대는 찾기 전에 읽는다. 찾는 사이 등록이나 해제가 끼면 옛 세대가 남아 다음 호출이 다시 찾는다.
        const uint32    generation = TypeRegistry::getGeneration();
        const EnumInfo* pCached    = nullptr;
        if ( _slot.tryGet( generation, pCached ) )
            return pCached;
        const EnumInfo* pInfo = pRegistry->findEnumByTypeFullyQualifiedName( enumTypeFullyQualifiedName );
        _slot.set( generation, pInfo );
        return pInfo;
    }

    const utf8* EnumNameCache::requireEnumText( const EnumInfo* pInfo, int64 value, const hashed_string& enumTypeFullyQualifiedName )
    {
        const utf8* const pText = pInfo != nullptr ? pInfo->findTextByValue( value ) : nullptr;
        if ( pText != nullptr )
            return pText;
        const utf8* pReason = "the value is not a declared enumerator or the enum gives no ENUMERATOR( Text )";
        if ( pInfo == nullptr )
            pReason = TypeRegistry::findBound() != nullptr ? "it has no ENUM() registration" : "this process has not bound engine services (TypeRegistry)";
        FatalFormat::reportFatalError( "enum '%#' has no text for value %# - %#", enumTypeFullyQualifiedName.c_str(), value, pReason );
        return pText;
    }

    const void* EnumNameCache::requireEnumData( const EnumInfo* pInfo, int64 value, uint64 typeKey, const hashed_string& enumTypeFullyQualifiedName )
    {
        const utf8* pReason = nullptr;
        if ( pInfo == nullptr )
            pReason = TypeRegistry::findBound() != nullptr ? "it has no ENUM() registration" : "this process has not bound engine services (TypeRegistry)";
        else if ( pInfo->_pData == nullptr )
            pReason = "the enum gives no ENUMERATOR( Data )";
        else if ( pInfo->_dataTypeKey != typeKey )
            pReason = "the requested type is not the ENUM( Data ) type";
        else if ( value < 0 || pInfo->_countValue <= value )
            pReason = "the value is not a declared enumerator";
        if ( pReason != nullptr )
            FatalFormat::reportFatalError( "enum '%#' has no data for value %# - %#", enumTypeFullyQualifiedName.c_str(), value, pReason );
        return pInfo->_pData;
    }

    void EnumNameCache::reportMissing( const hashed_string& enumTypeFullyQualifiedName )
    {
        const bool bBound = TypeRegistry::findBound() != nullptr;
        SW_LOG_ERROR_ID( "Reflection.EnumInfoMissing", "enum '%#' cannot read text - %#", enumTypeFullyQualifiedName.c_str(),
                         bBound ? "it has no ENUM() registration" : "this process has not bound engine services (TypeRegistry)" );
    }
} // namespace sw
