#include "pch.h"

#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/World/Object/Component/FlagCatalog.h"
#include "Engine/World/Object/Component/TagCatalog.h"

namespace sw
{
    namespace
    {
        struct DeclarationCatalogSubsystemInternal
        {
            /**
             * @brief 표를 읽는 팩 차례를 @p outListPack 에 채웁니다. 아래 층(엔진)이 먼저 선언해 위 층이 같은 뿌리를 다시 적어도 철자를 대조할 수 있다.
             * @details 게임 팩은 게임이 싣는 팩 목록(`ContentPackList`) 차례다. 목록을 읽지 못하면 false 입니다(게임 팩 하나만 읽고 넘어가면 미니게임 팩의 이름이 선언되지 않는다).
             */
            [[nodiscard]] static bool collectPacks( vector<string>& outListPack )
            {
                outListPack                         = { string( constant::path::kEnginePack ), string( constant::path::kEditorPack ), string( constant::path::kCommonPack ) };
                const GameConfig* const pGameConfig = engine::EngineScopeUtil::findSubsystem<GameConfig>();
                if ( pGameConfig == nullptr || pGameConfig->_packRoot.get().empty() )
                    return true;
                const expected<ContentPackList> packs = ContentPackList::load( pGameConfig->_packRoot.get() );
                if ( packs.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "DeclarationTable.PackListUnreadable", "the packs of game '%#' could not be listed: %#", pGameConfig->_packRoot.c_str(), packs.error() );
                    return false;
                }
                for ( const ContentPackList::Entry& pack : packs->getPacks() )
                {
                    VectorUtil::addUnique( outListPack, pack._packRoot );
                }
                return true;
            }

            /** @brief 팩 매니페스트(@p pManifest — 없는 팩은 nullptr)가 적은 @p file 종류의 표(소유자를 단 줄 포함)를 모두 읽어 올립니다. 엔진 팩의 필수 표가 없으면 오류다. */
            template <typename TTable, typename TName>
            static bool declareTable( string_view pack, const ContentPackManifest* pManifest, const DeclarationCatalogSubsystem::File& file, vector<TName>* pOutListAdded )
            {
                bool bDeclared = false;
                if ( pManifest != nullptr )
                {
                    for ( const ContentPackEntry& entry : pManifest->getEntries() )
                    {
                        const optional<string> guidAssetID = entry._guid.and_then( AssetIndex::resolve );
                        const string           entryType   = ContentPackManifest::makeEntryType( entry, guidAssetID );
                        const bool             bBroken     = entryType.empty() && AssetIO::getContentSource() == ContentSource::Source; // 소스의 색인에 없는 GUID 는 끊어진 줄이다 — 표일 수 있어 멈춘다
                        if ( bBroken == false && entryType != file._pType )
                            continue;
                        const expected<string> path = ContentPackManifest::makeEntryID( pack, entry, guidAssetID );
                        if ( path.has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "DeclarationTable.TableUnresolved", "pack '%#' table '%#': %#", pack, file._pType, path.error() );
                            return false;
                        }
                        TTable     table;
                        const bool bTableDeclared = table.loadFromAsset( AssetID{ *path } ) && table.declareAll( *path, pOutListAdded );
                        if ( bTableDeclared == false )
                            return false;
                        bDeclared = true;
                    }
                }
                const bool bRequired = file._bRequiredInEnginePack && pack == constant::path::kEnginePack;
                if ( bDeclared || bRequired == false )
                    return true;
                SW_LOG_ERROR_ID( "DeclarationTable.RequiredTableNotDeclared", "the engine pack manifest does not list its '%#' table", file._pType );
                return false;
            }

            /** @brief @p pack 의 표를 올립니다. @p pOutAdded 가 있으면 새로 더한 이름을 거기 붙인다(기동 때는 빼지 않으므로 없다). 매니페스트가 없는 팩은 선언한 표가 없다. */
            static bool declarePack( string_view pack, DeclaredNameSet* pOutAdded )
            {
                const expected<ContentPackManifest> manifest = ContentPackManifest::load( pack );
                if ( manifest.has_value() == false && manifest.error().type() != Error::Type::NotFound )
                {
                    SW_LOG_ERROR_ID( "DeclarationTable.ManifestInvalid", "pack '%#': %#", pack, manifest.error() );
                    return false;
                }
                const ContentPackManifest* const pManifest = manifest.findValue();
                // 표마다 한 번, 목록 차례로 읽는다. 하나가 틀리면 뒤의 표는 읽지 않는다.
                bool bDeclared = true;
#define SW_DECLARATION_TABLE_READ( id, type, bRequiredInEnginePack ) \
    bDeclared = bDeclared && declareTable<id##Catalog>( pack, pManifest, DeclarationCatalogSubsystem::k##id##TableFile, pOutAdded != nullptr ? &pOutAdded->_list##id : nullptr );
                SW_DECLARATION_TABLE_LIST( SW_DECLARATION_TABLE_READ )
#undef SW_DECLARATION_TABLE_READ
                return bDeclared;
            }
        };
    } // namespace

    bool DeclarationCatalogSubsystem::declarePack( string_view packRoot, DeclaredNameSet& inoutAdded )
    {
        if ( DeclarationCatalogSubsystemInternal::declarePack( packRoot, &inoutAdded ) )
            return true;
        SW_LOG_ERROR_ID( "DeclarationTable.PackFailed", "the declaration tables of pack '%#' (its manifest's tags and flags) could not be read", packRoot );
        return false;
    }

    void DeclarationCatalogSubsystem::removeNames( DeclaredNameSet& inoutAdded )
    {
        // 자식 태그는 부모 뒤에 선언됐다 — 역순으로 빼야 부모를 뺄 때 남은 자식이 없다.
        for ( auto it = inoutAdded._listTag.rbegin(); it != inoutAdded._listTag.rend(); ++it )
        {
            const expected<void> removed = TagRegistry::remove( *it );
            if ( removed.has_value() == false )
                SW_LOG_ERROR_ID( "DeclarationTable.UndeclareFailed", "tag '%#' could not be undeclared: %#", removed.error().detail(), removed.error().message() );
        }
        for ( const FlagName& flag : inoutAdded._listFlag )
        {
            const expected<void> removed = FlagRegistry::remove( flag );
            if ( removed.has_value() == false )
                SW_LOG_ERROR_ID( "DeclarationTable.UndeclareFailed", "flag '%#' could not be undeclared: %#", removed.error().detail(), removed.error().message() );
        }
        inoutAdded._listTag.clear();
        inoutAdded._listFlag.clear();
    }

    SubsystemInitResult DeclarationCatalogSubsystem::initializeSubsystem()
    {
        using Internal = DeclarationCatalogSubsystemInternal;
        vector<string> listPack;
        if ( Internal::collectPacks( listPack ) == false )
            return SubsystemInitResult::Failed;
        for ( const string& pack : listPack )
        {
            if ( Internal::declarePack( pack, nullptr ) == false )
            {
                SW_LOG_ERROR_ID( "DeclarationTable.StartupFailed", "the declaration tables of pack '%#' (its manifest's tags and flags) could not be read - stopping startup", pack );
                return SubsystemInitResult::Failed;
            }
        }
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> DeclarationCatalogSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }

    // 선언 표는 팩 파일이다 - 마운트한 뒤에 읽는다. 태그 · 플래그를 담은 데이터를 읽는 단계(씬 · 카탈로그 · 쿠킹)가 이 뒤에 선다.
    SW_ENGINE_SUBSYSTEM( DeclarationCatalogSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<DeclarationCatalogSubsystem>();
    } );
} // namespace sw
