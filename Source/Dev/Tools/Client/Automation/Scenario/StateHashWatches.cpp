/**
 * @file StateHashWatches.cpp
 * @brief 감시 값 `Scene.StateHash` 입니다. 활성 씬의 오브젝트별 상태 해시 글(`SceneObjectHash::writeObjectReport`)이고, 개발 명령 `state.hash` · 단위 테스트 `SceneStateHashTest` 와 같은 해시다.
 * @details `<Store watch="Scene.StateHash" as="beforeSave"/>` 로 지금 글을 기억하고, 저장 → 복원 뒤 `<Expect watch="Scene.StateHash" sameAs="beforeSave"/>` 로 세계가 그대로인지 본다
 *          (장르 수직 슬라이스 `*_slice.scenario.xml`). 글이 줄마다 `해시 이름` 이라 다르면 실패 줄에 한쪽에만 있는 줄, 곧 달라진 오브젝트가 남는다(`AutomationEvaluator::compareWatch`).
 *          언리얼 Functional Test 의 세이브 왕복 · 유니티 Test Framework 의 상태 비교 자리.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneObjectHash.h"

namespace sw
{
    namespace
    {
        struct StateHashWatchesInternal
        {
            [[nodiscard]] static bool tryGetStateHash( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                if ( query._pManager == nullptr )
                {
                    outValue.setText( "no active scene to hash" );
                    return false;
                }
                vector<SceneObjectHash> listObject;
                SceneObjectHash::collectObjects( DevSceneIterationAccess::getKey(), *query._pManager, listObject );
                string report;
                SceneObjectHash::writeObjectReport( listObject, report );
                outValue.setText( report );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( sceneStateHash, "Scene.StateHash", "Per-object state hash lines of the active scene (Store it, then Expect sameAs after a save round trip)",
                               &StateHashWatchesInternal::tryGetStateHash, false, false, Simulation );
} // namespace sw
