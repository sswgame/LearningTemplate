/**
 * @file OccupantIndex.h
 * @brief 점유된 오브젝트에서 그것을 점유한 원천(겹침 원천 · 좌석이 있는 탈것 · 잡는 쪽)을 바로 찾는 역색인입니다. 매니저 하나에 하나씩 붙는 프레임 시스템입니다.
 * @details 점유 목록을 가진 쪽이 그 목록을 바꾸는 한 길에서 `add` · `remove` 를 부른다. 읽는 쪽은 원천 수만큼 컴포넌트를 훑지 않고 `findSources` 한 번으로 후보 원천만 얻는다.
 *          관계(`OccupantRelation`)마다 맵이 따로다. 원천은 오브젝트 핸들만 적는다(같은 오브젝트의 컴포넌트가 여럿이면 읽는 쪽이 골라낸다).
 *          - 겹침: 원천(`GimmickTriggerComponent`)이 겹친 것 목록을 바꾸는 한 길(`addOccupant` · `removeOccupant` · 사라진 핸들 거르기). 읽는 쪽은 이동기가 묻는 오르기 구역(캐릭터 층)이다.
 *          - 좌석 · 쥠: `VehicleSeatComponent::setOccupant` · `GrabberComponent::setHeld` 가 단일 핸들 칸을 바꾸는 한 길이다.
 *          - 따름: `FollowOwnerAIControllerComponent` 의 주인 칸은 `onBeginPlay` 가 심고 `setOwnerObject` 가 옮기며 `onUnregister` 가 뺀다. 읽는 쪽은 `recallFollowers` 다.
 *          - 좌석 칸은 상태 복원이 시작 뒤에도 덮어쓸 수 있어(RuntimeState) `VehicleSeatComponent::onStateApplied` 가 색인을 칸에 맞춘다.
 *          - 시작: 원천은 `onBeginPlay` 에서 이미 든 값(저장된 PROPERTY, 플레이 복원 · 핫 리로드는 사건을 다시 내지 않는다)을 `add` 로 넣는다. `add` 는 같은 쌍을 두 번 넣지 않는다.
 *          - 차례: 한 오브젝트가 점유된 원천의 순서는 먼저 점유된 순서다(실행마다 같다).
 *          - 스레드: 쓰기는 게임 스레드의 사건 · 시작 · 끝 · 등록 때만이고 틱 중에는 바뀌지 않는다(원천의 칸과 같은 보장). 병렬 틱이 `find` · `findSources` 로 읽는다.
 *          - 수명: 첫 원천의 `onRegister` 가 붙이고(`acquire`) 마지막의 `onUnregister` 가 뗀다(`release`). `ZoneSystem` 과 같이 GameFramework 의 프레임 시스템이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @brief 점유 관계의 종류입니다. 종류마다 색인 맵이 따로다. */
    ENUM()
    enum class OccupantRelation : uint8
    {
        Overlap = 0, ///< 점유된 것 = 트리거에 겹친 오브젝트, 원천 = 겹침 원천
        Seat,        ///< 점유된 것 = 앉은 탑승자, 원천 = 좌석이 있는 탈것
        Hold,        ///< 점유된 것 = 쥐어진 오브젝트, 원천 = 잡는 쪽
        Follow,      ///< 점유된 것 = 따라가는 대상(주인), 원천 = 주인을 따르는 조종자의 오브젝트
        Count,
    };

    /**
     * @class OccupantIndex
     * @brief 점유된 오브젝트 → 그것을 점유한 원천(오브젝트 핸들)의 목록입니다. 파일 머리말 참고.
     */
    class SW_GAME_API OccupantIndex final : public ISceneMainFrameSystem
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "OccupantIndex";

        OccupantIndex();

        /** @brief 매니저에 붙은 색인입니다. 겹침 원천이 하나도 등록되지 않았으면 nullptr 입니다. */
        static OccupantIndex* find( const GameObjectManager& manager );
        /** @brief 색인을 반환하고 쓰는 원천을 하나 올립니다. 없으면 붙입니다(원천의 `onRegister`, 게임 스레드, 틱 밖). */
        static OccupantIndex& acquire( GameObjectManager& manager );
        /** @brief 쓰는 원천을 하나 내립니다. 0 이 되면 뗍니다(원천의 `onUnregister`). */
        static void release( GameObjectManager& manager );

        /** @brief 일을 하지 않습니다 — 색인은 원천이 바꿀 때만 변합니다. */
        void runMain( GameObjectManager& manager, GameSeconds deltaTime ) override;
        /** @brief 씬 데이터를 읽거나 쓰지 않는다. */
        SceneFrameAccess getFrameAccess() const override;

        /** @brief @p occupant 가 @p source 에 점유됐다고 적습니다. 이미 적혀 있으면 그대로 둡니다. */
        void add( OccupantRelation relation, GameObjectHandle occupant, GameObjectHandle source );
        /** @brief @p occupant 가 @p source 에서 풀렸다고 지웁니다. 점유한 원천이 더는 없으면 항목을 뗍니다. */
        void remove( OccupantRelation relation, GameObjectHandle occupant, GameObjectHandle source );
        /** @brief @p occupant 를 점유한 원천들(먼저 점유한 순서)입니다. 없으면 nullptr 입니다. */
        const vector<GameObjectHandle>* findSources( OccupantRelation relation, GameObjectHandle occupant ) const;

        /**
         * @brief 겹친 것을 읽는 장치(밟힘 · 실어 나르기 · 오르기 구역 · 회로의 구역 노드)가 시작할 때 부르는 필수 감지체 검사입니다. 빠진 것이 있으면 오류를 남깁니다.
         * @details @p source 에 겹침 원천(`IOverlapOccupantSource`)과 겹침 사건을 내는 감지 트리거(트리거 강체 · 트리거 2D 콜라이더)가 모두 있어야 한다.
         *          막는 몸은 그 위에 선 것과 겹치지 않고 접촉 사건으로 가므로 트리거가 없으면 목록이 영영 빈다(막는 몸만 있던 `crumble_platform` 프리팹은 한 번도 무너지지 않았다).
         *          겹친 것을 읽는 새 장치는 `onBeginPlay` 에서 이것을 부른다. @p pReader 는 오류 글에 적는 읽는 쪽 이름이다.
         */
        static void requireOverlapSensor( const GameObject& source, const utf8* pReader );

    private:
        unordered_map<GameObjectHandle, vector<GameObjectHandle>> _sourceMaps[static_cast<size_t>( OccupantRelation::Count )];
        uint32                                                    _userCount;
    };
} // namespace sw
