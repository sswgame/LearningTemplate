#include "pch.h"

#include "Engine/Config/PackStorageSettings.h"

#include "Core/Log/Logger.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool PackStorageSettings::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    void PackStorageSettings::validate( ValidationContext& context ) const
    {
        bool bValid = _listStoredExtension.empty() == false;
        for ( const string& extension : _listStoredExtension )
            bValid = bValid && extension.size() > 1 && extension[0] == '.';
        if ( bValid == false )
            context.addError( "PackStorageSettings.Invalid", "Pack storage settings name no stored extension, or name one that does not start with '.'" );
    }

    /** @brief 팩 저장 방식 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( PackStorage, AssetTypeDef::makeDataFile( "packstorage", AssetPathRule{ {}, {}, "packstorage.xml" }, AssetTypeLoader::of<PackStorageSettings>() ) );
} // namespace sw
