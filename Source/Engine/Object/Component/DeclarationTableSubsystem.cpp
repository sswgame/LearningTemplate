#include "pch.h"

#include "Engine/Object/Component/DeclarationTableSubsystem.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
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

            template <typename TTable>
            static bool declareTable( string_view pack, const DeclarationTableFile& file )
            {
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                pathBuilder.appendFormat( "%#/%#", pack, file._pPath );
                const string  path{ pathBuilder.view() };
                const AssetID assetID{ path };
                const bool    bRequired = file._bRequiredInEnginePack && pack == constant::path::kEnginePack;
                if ( bRequired == false && AssetIO::hasAsset( assetID ) == false )
                    return true;
                TTable table;
                return table.loadFromAsset( assetID ) && table.declareAll( path );
            }

            static bool declarePack( string_view pack )
            {
                static_assert( SW_COUNT_OF( DeclarationTableSubsystem::kArrTableFile ) == 2, "a new declaration table needs its reader here" );
                return declareTable<TagTable>( pack, DeclarationTableSubsystem::kArrTableFile[0] ) && declareTable<FlagTable>( pack, DeclarationTableSubsystem::kArrTableFile[1] );
            }
        };
    } // namespace

    SubsystemInitResult DeclarationTableSubsystem::initializeSubsystem()
    {
        using Internal = DeclarationTableInternal;
        for ( const string& pack : Internal::collectPacks() )
        {
            if ( Internal::declarePack( pack ) == false )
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
