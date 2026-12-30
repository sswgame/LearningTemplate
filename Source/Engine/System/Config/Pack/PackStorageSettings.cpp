#include "pch.h"

#include "Engine/System/Config/Pack/PackStorageSettings.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/Pack/PackEntryStorageRule.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void PackStorageSettings::validate( ValidationContext& context ) const
    {
        bool bValid     = _listStoredExtension.empty() == false;
        bool bRangeRead = false;
        for ( const string& extension : _listStoredExtension )
        {
            bValid     = bValid && extension.size() > 1 && extension[0] == '.';
            bRangeRead = bRangeRead || StringUtil::equals( extension, PackEntryStorageRule::kRangeReadExtension, TextCase::IgnoreCase );
        }
        if ( bValid == false )
            context.addError( "PackStorageSettings.Invalid", "Pack storage settings name no stored extension, or name one that does not start with '.'" );
        // 범위로 읽는 텍스처가 목록에 없으면 쿠킹이 그 항목마다 `PackEntryStorageRule::select` 에서 진다 — 설정 읽기에서 한 번 거절한다.
        if ( bRangeRead == false )
            context.addError( "PackStorageSettings.RangeReadNotStored", "Pack storage settings must store '%#' uncompressed (mip streaming reads texture ranges)", PackEntryStorageRule::kRangeReadExtension );
    }

    /** @brief 팩 저장 방식 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( PackStorage, AssetTypeDesc::makeDataFile( "packstorage", AssetTypeDesc::PathRule{ {}, {}, "pack_storage.xml" }, AssetTypeLoader::of<PackStorageSettings>() ) );
} // namespace sw
