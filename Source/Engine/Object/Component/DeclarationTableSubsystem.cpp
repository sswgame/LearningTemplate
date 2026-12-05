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
#include "Engine/Content/Pack/AssetCookRoot.h"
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

            static string makeTablePath( string_view pack, string_view fileName )
            {
                StringBuilder<constant::buffer::kMax256> path;
                path.appendFormat( "%#/data/%#", pack, fileName );
                return string( path.view() );
            }

            /** @brief 팩 하나의 태그 표를 읽어 선언합니다. 표가 없으면 엔진 팩만 실패다. */
            static bool declareTags( string_view pack )
            {
                const string  path = makeTablePath( pack, "tags.xml" );
                const AssetID assetID{ path };
                if ( pack != constant::path::kEnginePack && AssetIO::hasAsset( assetID ) == false )
                    return true;
                TagTable table;
                return table.loadFromAsset( assetID ) && table.declareAll( path );
            }

            /** @brief 팩 하나의 플래그 표를 읽어 선언합니다. 표가 없는 팩은 플래그를 선언하지 않는다. */
            static bool declareFlags( string_view pack )
            {
                const string  path = makeTablePath( pack, "flags.xml" );
                const AssetID assetID{ path };
                if ( AssetIO::hasAsset( assetID ) == false )
                    return true;
                FlagTable table;
                return table.loadFromAsset( assetID ) && table.declareAll( path );
            }
        };
    } // namespace

    SubsystemInitResult DeclarationTableSubsystem::initializeSubsystem()
    {
        using Internal = DeclarationTableInternal;
        for ( const string& pack : Internal::collectPacks() )
        {
            if ( Internal::declareTags( pack ) == false || Internal::declareFlags( pack ) == false )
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

// 공용 팩의 태그 표도 상수로 읽는다 - 쓰는 것만 담는 팩 쿠킹의 뿌리다(`AssetCookRoot.h`). 엔진 표는 `TagTable.cpp` 가 올린다.
SW_ASSET_COOK_ROOT( CommonTagTable, "common/data/tags.xml" );
