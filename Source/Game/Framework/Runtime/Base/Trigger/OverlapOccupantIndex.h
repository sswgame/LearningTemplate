/**
 * @file OverlapOccupantIndex.h
 * @brief 겹친 오브젝트에서 그것이 겹친 겹침 원천(보통 기믹 트리거)을 바로 찾는 역색인입니다. 매니저 하나에 하나씩 붙는 프레임 시스템입니다.
 * @details 원천(`GimmickTriggerComponent`)이 겹친 것 목록을 바꾸는 한 길(`addOccupant` · `removeOccupant` · 사라진 핸들 거르기)에서 `add` · `remove` 를 부른다.
 *          읽는 쪽(이동기가 묻는 오르기 구역, 캐릭터 층)은 구역 수만큼 목록을 훑지 않고 `findSources` 한 번으로 후보 구역만 얻는다. 기믹을 모르고 겹침 원천의 오브젝트 핸들만 안다.
 *          - 시작: 원천은 `onBeginPlay` 에서 이미 든 목록(저장된 PROPERTY, 플레이 복원 · 핫 리로드는 겹침 사건을 다시 내지 않는다)을 `add` 로 넣는다. `add` 는 같은 쌍을 두 번 넣지 않는다.
 *          - 차례: 한 오브젝트가 겹친 원천의 순서는 먼저 겹친 순서다(원천 목록 순서와 무관하다, 한 오브젝트가 구역 둘에 겹쳐도 결과가 실행마다 같다).
 *          - 스레드: 쓰기는 게임 스레드의 겹침 사건 · 시작 · 끝 · 등록 때만이고 틱 중에는 바뀌지 않는다(원천의 목록과 같은 보장). 병렬 틱이 `find` · `findSources` 로 읽는다.
 *          - 수명: 첫 원천의 `onRegister` 가 붙이고(`acquire`) 마지막의 `onUnregister` 가 뗀다(`release`). `ZoneSystem` 과 같이 GameFramework 의 프레임 시스템이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Object/GameObject/Tick/ISceneFrameSystem.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class OverlapOccupantIndex
     * @brief 겹친 오브젝트 → 그것이 든 겹침 원천(오브젝트 핸들)의 목록입니다. 파일 머리말 참고.
     */
    class SW_GAME_API OverlapOccupantIndex final : public ISceneMainFrameSystem
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "OverlapOccupantIndex";

        OverlapOccupantIndex();

        /** @brief 매니저에 붙은 색인입니다. 겹침 원천이 하나도 등록되지 않았으면 nullptr 입니다. */
        static OverlapOccupantIndex* find( const GameObjectManager& manager );
        /** @brief 색인을 반환하고 쓰는 원천을 하나 올립니다. 없으면 붙입니다(원천의 `onRegister`, 게임 스레드, 틱 밖). */
        static OverlapOccupantIndex& acquire( GameObjectManager& manager );
        /** @brief 쓰는 원천을 하나 내립니다. 0 이 되면 뗍니다(원천의 `onUnregister`). */
        static void release( GameObjectManager& manager );

        /** @brief 일을 하지 않습니다 — 색인은 원천이 바꿀 때만 변합니다. */
        void runMain( GameObjectManager& manager, GameSeconds deltaTime ) override;
        /** @brief 씬 데이터를 읽거나 쓰지 않는다. */
        SceneFrameAccess getFrameAccess() const override;

        /** @brief @p occupant 가 @p source 에 겹쳤다고 적습니다. 이미 적혀 있으면 그대로 둡니다. */
        void add( GameObjectHandle occupant, GameObjectHandle source );
        /** @brief @p occupant 가 @p source 에서 나갔다고 지웁니다. 겹친 원천이 더는 없으면 항목을 뗍니다. */
        void remove( GameObjectHandle occupant, GameObjectHandle source );
        /** @brief @p occupant 가 겹친 원천들(먼저 겹친 순서)입니다. 겹친 곳이 없으면 nullptr 입니다. */
        const vector<GameObjectHandle>* findSources( GameObjectHandle occupant ) const;

    private:
        unordered_map<GameObjectHandle, vector<GameObjectHandle>> _mapSource;
        uint32                                                    _userCount;
    };
} // namespace sw
