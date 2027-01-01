#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/Interface/CookDataValidator.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"

namespace sw
{
    namespace
    {
        struct WorldCatalogCookCheck
        {
            /**
             * @brief 전환 @p transition 이 월드 @p world 에서 트는 시퀀스의 오브젝트가 맵 씬 @p document 에 있는지 봅니다 — 나가기는 떠나는 월드, 도착은 도착 월드의 씬이다.
             * @details shortcut: 다른 팩의 월드로 가는 전환의 시퀀스는 그 씬을 읽지 않아 보지 못한다(실행할 때 오류로 알린다). 팩을 넘는 전환이 생기면 검사가 팩 목록을 받는다.
             */
            static bool validateSequences( const WorldTransitionDef& transition, const WorldDef& world, const SceneDocument& document )
            {
                string role{ "전환 " };
                role.append( transition._id.view() );
                bool       bValid         = true;
                const bool bLeaves        = transition._from.key() == world._id;
                const bool bArrives       = transition._to.key() == world._id;
                const bool bExitSequence  = bLeaves && transition._exit.has_value() && transition._exit->_sequence.empty() == false;
                const bool bEnterSequence = bArrives && transition._arrive.has_value() && transition._arrive->_sequence.empty() == false;
                if ( bExitSequence )
                    bValid = world.validateSceneObject( document, transition._exit->_sequence, role );
                if ( bEnterSequence )
                    bValid = world.validateSceneObject( document, transition._arrive->_sequence, role ) && bValid;
                return bValid;
            }

            /** @brief 월드 파일 @p assetID 의 줄마다 맵 씬을 읽어 봅니다(`WorldDef::validateScene`) — 없는 씬 · 입구 오브젝트 · 레이어 · 전환의 시퀀스, 스트리밍 셀에 든 입구, 열 수 없는 방식. 틀린 줄을 모두 알린다. */
            static bool validateWorlds( string_view assetID )
            {
                const SharedAssetRef<WorldCatalog> pCatalog = SharedAssetCache<WorldCatalog>::load( assetID );
                if ( pCatalog == nullptr )
                    return false; // 까닭은 읽기가 남겼다
                bool bValid = true;
                for ( const WorldDef& world : pCatalog->getWorlds() )
                {
                    SceneDocument document{};
                    const bool    bSceneRead = world.validateMap( assetID ) && document.load( AssetID{ world._map.get() } ) &&
                                               SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), document, world._map.get() ); // 스트리밍하지 않는 씬이면 할 일이 없다
                    bValid                   = bSceneRead && world.validateScene( document ) && bValid;
                    if ( bSceneRead == false )
                        continue;
                    for ( const WorldTransitionDef& transition : pCatalog->getTransitions() )
                    {
                        bValid = validateSequences( transition, world, document ) && bValid;
                    }
                }
                return bValid;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( CookDataValidator, Worlds, "Worlds", ".worlds.xml", &WorldCatalogCookCheck::validateWorlds ); // 팩이 선언하는 종류라 `kAssetType` 에는 접미사가 없다
} // namespace sw
