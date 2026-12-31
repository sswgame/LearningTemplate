#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<Mod id version minContentVersion maxContentVersion priority>` 입니다. */
    REFLECT()
    struct ModManifestRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id;
        PROPERTY( Required )
        string _version;
        PROPERTY( Required )
        uint32 _minContentVersion{ 0 };
        PROPERTY( Required )
        uint32 _maxContentVersion{ 0 };
        PROPERTY( Required )
        int32 _priority{ 0 };
    };

    /** @brief `<Dependency id minVersion optional/>` 입니다. */
    REFLECT()
    struct ModDependencyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id;
        PROPERTY( Required )
        string _minVersion;
        PROPERTY( Required, Name = "optional" )
        bool _bOptional{ false }; ///< NOLINT(sw-bool-flag): 스키마 집합체다(XMLFields 가 칸마다 쓴다)
    };

    /** @brief `<Conflict id/>` 입니다. */
    REFLECT()
    struct ModConflictDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id;
    };

    /** @brief `<Override path/>` · `<Layer path/>` 입니다. */
    REFLECT()
    struct ModPathDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _path;
    };

    namespace
    {
        struct ModManifestInternal
        {
            /** @brief 읽은 id @p text 의 꼴(a-z · 0-9 · _, 1 ~ kMaxIDLength 자)을 봅니다. 틀리면 이유를 남기고 false 입니다. */
            [[nodiscard]] static bool validateID( string_view text, const utf8* pElement, ValidationContext& context )
            {
                if ( ModManifest::isValidID( text ) == false )
                {
                    context.addError( "ModManifest.BadID", "id '%#' of <%#> must be 1 to %# characters of a-z, 0-9 and _", text, pElement,
                                      ModManifest::kMaxIDLength );
                    return false;
                }
                return true;
            }

            /** @brief 읽은 판 글 @p text(`major.minor.patch`)를 풉니다. 틀리면 이유를 남기고 false 입니다. */
            [[nodiscard]] static bool parseVersion( string_view text, const utf8* pName, const utf8* pElement, ValidationContext& context, ModuleVersion& outVersion )
            {
                if ( ModuleVersion::parse( text, outVersion ) == false )
                {
                    context.addError( "ModManifest.BadVersion", "'%#' of <%#> is '%#', not major.minor.patch (each 0 to %#)", pName, pElement, text, ModuleVersion::kMaxPart );
                    return false;
                }
                return true;
            }

            /**
             * @brief 덮어쓰기 경로를 확인합니다. 정규형(소문자 · `/` · `..` 없음)이고, 도메인 아래 파일이며, 모드 도메인(`mods/`) 밖이어야 합니다.
             * @details 정규화해서 받지 않고 정규형만 받는다 — 매니페스트와 팩 항목이 같은 글이어야 팩 검사가 글 비교 하나로 끝나고, 대소문자 · 구분자가 다른 같은 경로가 둘로 갈리지 않는다.
             */
            [[nodiscard]] static bool validateOverridePath( string_view path, ValidationContext& context )
            {
                const string normalized       = AssetPaths::normalizeAssetID( path );
                const bool   bNormalForm      = normalized.empty() == false && normalized == path;
                const bool   bFileUnderDomain = path.find( '/' ) != string_view::npos && StringUtil::endsWith( path, "/" ) == false;
                if ( bNormalForm == false || bFileUnderDomain == false )
                {
                    context.addError( "ModManifest.BadOverride", "override '%#' is not an asset id in normal form (lowercase, '/', a file under a domain, no '..')", path );
                    return false;
                }
                if ( AssetPaths::isUnderDomain( path, ModManifest::kModDomainRoot ) )
                {
                    context.addError( "ModManifest.OverridesModContent", "override '%#' is under '%#/' - a mod overrides base game assets, not another mod's", path, ModManifest::kModDomainRoot );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    bool ModManifest::isValidID( string_view id )
    {
        return CharUtil::isBoundedText( id, kMaxIDLength, []( utf8 ch )
        { return CharUtil::isLower( ch ) || CharUtil::isDigit( ch ) || ch == '_'; } );
    }

    string ModManifest::makePackRoot( string_view id )
    {
        return AssetPaths::makeAssetID( kModDomainRoot, id );
    }

    string ModManifest::makeLayerRoot( string_view id )
    {
        return AssetPaths::makeAssetID( makePackRoot( id ), kLayerFolder );
    }

    bool ModManifest::parseXMLText( string_view text, string_view sourceName, ModManifest& outManifest )
    {
        // 문서 하나의 판정은 문맥 하나에 적고, 어느 자리에서 멈추든 끝에서 한 번 낸다.
        ValidationContext context( sourceName );
        const bool        bRead = [&]
        {
            using Internal = ModManifestInternal;
            XMLDocument doc;
            if ( doc.parse( text, sourceName ) == false )
            {
                context.addError( "ModManifest.NotXML", "could not be parsed: %#", doc.getLastError() );
                return false;
            }
            const XMLNode root = doc.getRoot( kRootElement );
            if ( root.isValid() == false )
            {
                context.addError( "ModManifest.WrongRoot", "has no <%#> root", kRootElement );
                return false;
            }

            // 속성은 리플렉션 필수 칸이다 — 빠진 칸(XMLFields.RequiredFieldMissing) · 숫자가 아닌 글(XMLFields.ValueUnreadable) · 모르는 속성을 이름과 함께 알린다.
            auto [rootDef, bRootDefRead] = XMLFields::readProperties<ModManifestRootDef>( root, context, nullptr, &XMLFields::isChildReadByCaller );
            if ( bRootDefRead == false )
                return false;
            ModManifest manifest;
            if ( Internal::validateID( rootDef._id, kRootElement, context ) == false || Internal::parseVersion( rootDef._version, "version", kRootElement, context, manifest._version ) == false )
                return false;
            manifest._id                = rootDef._id;
            manifest._minContentVersion = rootDef._minContentVersion;
            manifest._maxContentVersion = rootDef._maxContentVersion;
            manifest._priority          = rootDef._priority;
            if ( manifest._minContentVersion > manifest._maxContentVersion )
            {
                context.addError( "ModManifest.BadContentRange", "minContentVersion %# is above maxContentVersion %#", manifest._minContentVersion,
                                  manifest._maxContentVersion );
                return false;
            }

            // 원소 순회 · 모르는 원소(스크립트 · 네이티브 코드를 가리키는 원소는 형식에 없다) 오류는 카탈로그 표 한 곳이 한다. 셋 다 없어도 맞는 매니페스트라 세지 않는다.
            using Element                          = XMLCatalogElement<ModManifest>;
            static constexpr Element kArrElement[] = {
                Element::of<&ModManifest::readDependency>( "Dependency" ).uncounted(),
                Element::of<&ModManifest::readConflict>( "Conflict" ).uncounted(),
                Element::of<&ModManifest::readOverride>( "Override" ).uncounted(),
                Element::of<&ModManifest::readLayer>( "Layer" ).uncounted(),
            };
            if ( XMLCatalogLoader::readInDocumentOrder( manifest, XMLCatalogRoot{ doc, root }, context, kArrElement ).isClean() == false )
                return false;
            for ( const Dependency& dependency : manifest._listDependency )
            {
                if ( VectorUtil::contains( manifest._listConflict, dependency._id ) )
                {
                    context.addError( "ModManifest.DependsOnConflict", "'%#' is both a dependency and a conflict", dependency._id );
                    return false;
                }
            }
            outManifest = std::move( manifest );
            return true;
        }();
        (void)context.report();
        return bRead;
    }

    bool ModManifest::readDependency( const XMLNode& node, ValidationContext& context )
    {
        using Internal       = ModManifestInternal;
        auto [def, bDefRead] = XMLFields::readProperties<ModDependencyDef>( node, context );
        if ( bDefRead == false || Internal::validateID( def._id, "Dependency", context ) == false )
            return false;
        Dependency dependency;
        if ( Internal::parseVersion( def._minVersion, "minVersion", "Dependency", context, dependency._minVersion ) == false )
            return false;
        dependency._id        = def._id;
        dependency._bOptional = def._bOptional;
        if ( dependency._id == _id || findDependency( dependency._id ) != nullptr )
        {
            context.addError( "ModManifest.BadDependency", "dependency '%#' is the mod itself or listed twice", dependency._id );
            return false;
        }
        _listDependency.push_back( std::move( dependency ) );
        return true;
    }

    bool ModManifest::readConflict( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ModConflictDef>( node, context );
        if ( bDefRead == false || ModManifestInternal::validateID( def._id, "Conflict", context ) == false )
            return false;
        string conflictID = def._id;
        if ( conflictID == _id || VectorUtil::contains( _listConflict, conflictID ) )
        {
            context.addError( "ModManifest.BadConflict", "conflict '%#' is the mod itself or listed twice", conflictID );
            return false;
        }
        _listConflict.push_back( std::move( conflictID ) );
        return true;
    }

    bool ModManifest::readAssetPath( const XMLNode& node, ValidationContext& context, vector<string>& outList ) const
    {
        // 층은 덮어쓰기와 같은 경로 규칙이다(정규형 · 기본 에셋만) — 한 에셋을 통째로 바꾸면서 그 위에 차이를 얹는 것은 뜻이 없어 겹치면 거절한다.
        auto [def, bDefRead] = XMLFields::readProperties<ModPathDef>( node, context );
        if ( bDefRead == false || ModManifestInternal::validateOverridePath( def._path, context ) == false )
            return false;
        const string_view path = def._path;
        if ( VectorUtil::contains( _listOverride, string{ path } ) || VectorUtil::contains( _listLayer, string{ path } ) )
        {
            context.addError( "ModManifest.DuplicateOverride", "'%#' is listed twice (as an override or a layer)", path );
            return false;
        }
        outList.emplace_back( path );
        return true;
    }

    const ModManifest::Dependency* ModManifest::findDependency( string_view id ) const
    {
        return VectorUtil::findBy<&Dependency::_id>( _listDependency, id );
    }
} // namespace sw

#include "ModManifest.cpp.gen.inl"
