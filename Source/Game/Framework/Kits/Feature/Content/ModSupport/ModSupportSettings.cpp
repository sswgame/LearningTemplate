#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSupportSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/DataPath.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModManifest.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief `<Overridable prefix>` · `<Overridable path>` 한 줄의 칸입니다. 둘 중 하나만 적는다(`ModSupportSettings::readOverridable` 이 본다).
     * @details 이 .cpp 만 쓰는 형식이라 헤더에 두지 않는다. 리플렉션 등록은 파일 끝의 `ModSupportSettings.cpp.gen.inl` 이 한다.
     */
    REFLECT()
    struct ModOverridableLine
    {
        REFLECT_BODY();

        PROPERTY()
        string _prefix{}; ///< 기본 에셋 폴더(끝 `/`) — 폴더는 정체성이 없어 글이다
        PROPERTY()
        DataPath _path; ///< 기본 에셋 파일 하나
    };

    bool ModSupportSettings::parseXMLText( string_view text, string_view sourceName, ModSupportSettings& outSettings )
    {
        // 데이터 문서 길로 읽는다 — 조건(`_when`)을 푼다.
        XMLDocument doc;
        if ( doc.parseData( text, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "ModSupportSettings.NotXML", "Mod support settings '%#' could not be parsed: %#", sourceName, doc.getLastError() );
            return false;
        }
        return parseDocument( doc, sourceName, outSettings );
    }

    bool ModSupportSettings::parseDocument( const XMLDocument& doc, string_view sourceName, ModSupportSettings& outSettings )
    {
        // 문서 하나의 판정은 문맥 하나에 적고, 어느 자리에서 멈추든 끝에서 한 번 낸다.
        ValidationContext context( sourceName );
        const bool        bRead = [&]
        {
            const XMLNode root = doc.getRoot( kRootElement );
            if ( root.isValid() == false )
            {
                context.addError( "ModSupportSettings.WrongRoot", "has no <%#> root", kRootElement );
                return false;
            }
            // 한계는 리플렉션 칸이다 — 빠진 칸(XMLFields.RequiredFieldMissing) · 0 인 한계(XMLFields.ValueOutOfRange) · 숫자가 아닌 글을 모두 이름과 함께 알린다.
            auto [settings, bSettingsRead] = XMLFields::readProperties<ModSupportSettings>( root, context );
            if ( bSettingsRead == false )
                return false;
            using Element                          = XMLCatalogElement<ModSupportSettings>;
            static constexpr Element kArrElement[] = {
                Element::of<&ModSupportSettings::readOverridable>( "Overridable" ).uncounted(), // 없으면 덮어쓰기를 받지 않는 정책이다(빈 목록이 맞다)
            };
            if ( XMLCatalogLoader::readInDocumentOrder( settings, XMLCatalogRoot{ doc, root }, context, kArrElement ).isClean() == false )
                return false;
            outSettings = std::move( settings );
            return true;
        }();
        (void)context.report();
        return bRead;
    }

    bool ModSupportSettings::readOverridable( const XMLNode& node, ValidationContext& context )
    {
        auto [line, bLineRead] = XMLFields::readProperties<ModOverridableLine>( node, context );
        if ( bLineRead == false )
            return false;
        const string_view prefix = line._prefix;
        if ( line._path.isSet() )
        {
            const string_view path = line._path.get();
            // 파일 하나 — 폴더(끝 `/`)나 정규형이 아닌 글은 받지 않는다(검사는 정확히 같은 id 만 연다). 접두와 함께 적으면 어느 쪽인지 알 수 없다.
            const bool bFile = prefix.empty() && StringUtil::endsWith( path, "/" ) == false && AssetPaths::normalizeAssetID( path ) == path;
            if ( bFile == false || AssetPaths::isUnderDomain( path, ModManifest::kModDomainRoot ) )
            {
                context.addError( "ModSupportSettings.BadPath", "overridable path '%#' must be one normal-form asset file outside 'mods/', without a prefix on the same line",
                                  path );
                return false;
            }
            _listOverridablePath.emplace_back( path );
            return true;
        }
        // 접두는 정규형 폴더(끝 `/`)만 받는다 — `game/hub/data` 가 `game/hub/database/…` 까지 열지 않게.
        const string_view folder     = prefix.empty() ? prefix : prefix.substr( 0, prefix.size() - 1 );
        const bool        bFolder    = prefix.size() > 1 && StringUtil::endsWith( prefix, "/" ) && AssetPaths::normalizeAssetID( folder ) == folder;
        const bool        bModFolder = StringUtil::equals( folder, ModManifest::kModDomainRoot ) || AssetPaths::isUnderDomain( folder, ModManifest::kModDomainRoot );
        if ( bFolder == false || bModFolder )
        {
            context.addError( "ModSupportSettings.BadPrefix", "overridable prefix '%#' must be a normal-form asset folder ending in '/' outside 'mods/'",
                              prefix );
            return false;
        }
        _listOverridablePrefix.emplace_back( prefix );
        return true;
    }

    bool ModSupportSettings::loadFromAsset( const AssetID& assetID, ModSupportSettings& outSettings )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "ModSupportSettings.NotFound", "Mod support settings '%#' could not be read", assetID.view() );
            return false;
        }
        // 에셋 id 로 합친다 — 조건 · 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받는다(글 입구 `parseXMLText` 는 id 가 없다).
        XMLDocument doc;
        if ( doc.parseAssetText( text, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "ModSupportSettings.NotXML", "Mod support settings '%#' could not be parsed: %#", assetID.view(), doc.getLastError() );
            return false;
        }
        return parseDocument( doc, assetID.view(), outSettings );
    }

    bool ModSupportSettings::isOverridable( string_view assetID ) const
    {
        for ( const string& prefix : _listOverridablePrefix )
        {
            if ( StringUtil::startsWith( assetID, prefix ) )
                return true;
        }
        return VectorUtil::contains( _listOverridablePath, assetID );
    }

    /** @brief 모드 정책 데이터 종류입니다 — 게임 팩마다 `game/<팩>/data/modsupport.xml`(`GamePackDataUtil::tryMakeKindPath`). 데이터 검사가 이 로더로 읽는다. */
    SW_ASSET_TYPE( ModSupportSettings, AssetTypeDef::makePackData( ModSupportSettings::kDataKind, AssetTypeLoader::with<ModSupportSettings, &ModSupportSettings::loadFromAsset>() ) );
} // namespace sw

#include "ModSupportSettings.cpp.gen.inl"
