#include "pch.h"

#include "Engine/Object/Component/DeclarationTableSubsystem.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Object/Component/FlagTable.h"
#include "Engine/Object/Component/TagTable.h"

namespace sw
{
    namespace
    {
        struct DeclarationTableInternal
        {
            /** @brief 표를 읽는 팩 차례입니다. 아래 층(엔진)이 먼저 선언해 위 층이 같은 뿌리를 다시 적어도 철자를 대조할 수 있다. */
            static vector<string> collectPacks()
            {
                vector<string>          listPack{ string( constant::path::kEnginePack ), string( constant::path::kEditorPack ), string( constant::path::kCommonPack ) };
                const GameConfig* const pGameConfig = engine::findSubsystem<GameConfig>();
                if ( pGameConfig != nullptr && pGameConfig->_packRoot.get().empty() == false )
                    listPack.push_back( pGameConfig->_packRoot.get() );
                return listPack;
            }

            template <typename TTable, typename TName>
            static bool declareTable( string_view pack, const DeclarationTableFile& file, vector<TName>* pOutListAdded )
            {
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                pathBuilder.appendFormat( "%#/%#", pack, file._pPath );
                const string  path{ pathBuilder.view() };
                const AssetID assetID{ path };
                const bool    bRequired = file._bRequiredInEnginePack && pack == constant::path::kEnginePack;
                if ( bRequired == false && AssetIO::hasAsset( assetID ) == false )
                    return true;
                TTable table;
                return table.loadFromAsset( assetID ) && table.declareAll( path, pOutListAdded );
            }

            /** @brief @p pack 의 표를 올립니다. @p pOutAdded 가 있으면 새로 더한 이름을 거기 붙인다(기동 때는 빼지 않으므로 없다). */
            static bool declarePack( string_view pack, DeclaredNameSet* pOutAdded )
            {
                static_assert( SW_COUNT_OF( DeclarationTableSubsystem::kArrTableFile ) == 2, "a new declaration table needs its reader here" );
                return declareTable<TagTable>( pack, DeclarationTableSubsystem::kArrTableFile[0], pOutAdded != nullptr ? &pOutAdded->_listTag : nullptr ) &&
                       declareTable<FlagTable>( pack, DeclarationTableSubsystem::kArrTableFile[1], pOutAdded != nullptr ? &pOutAdded->_listFlag : nullptr );
            }
        };
    } // namespace

    bool DeclarationTableSubsystem::declarePack( string_view packRoot, DeclaredNameSet& inoutAdded )
    {
        if ( DeclarationTableInternal::declarePack( packRoot, &inoutAdded ) )
            return true;
        SW_LOG_ERROR_ID( "DeclarationTable.PackFailed", "the declaration tables of pack '%#' (data/tags.xml, data/flags.xml) could not be read", packRoot );
        return false;
    }

    void DeclarationTableSubsystem::removeNames( DeclaredNameSet& inoutAdded )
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

    SubsystemInitResult DeclarationTableSubsystem::initializeSubsystem()
    {
        using Internal = DeclarationTableInternal;
        for ( const string& pack : Internal::collectPacks() )
        {
            if ( Internal::declarePack( pack, nullptr ) == false )
            {
                SW_LOG_ERROR_ID( "DeclarationTable.StartupFailed", "the declaration tables of pack '%#' (data/tags.xml, data/flags.xml) could not be read - stopping startup", pack );
                return SubsystemInitResult::Failed;
            }
        }
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> DeclarationTableSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    // 선언 표는 팩 파일이다 - 마운트한 뒤에 읽는다. 태그 · 플래그를 담은 데이터를 읽는 단계(씬 · 카탈로그 · 쿠킹)가 이 뒤에 선다.
    SW_ENGINE_SUBSYSTEM( DeclarationTableSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        (void)scope.emplaceSubsystem<DeclarationTableSubsystem>();
    } );
} // namespace sw
