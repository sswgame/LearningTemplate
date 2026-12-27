/**
 * @file SmartObjectScheduleSlotProvider.h
 * @brief NPC 하루 일정의 `UseObject` 활동이 씬의 스마트 오브젝트(`SmartObjectComponent`) 슬롯을 시간 창으로 예약하는 어댑터입니다.
 * @details 후보 슬롯은 씬을 훑지 않고 컴포넌트 레지스트리의 스마트 오브젝트 목록에서 모은다.
 *          일정은 계획을 세울 때 슬롯을 예약하고(`reserve`) 블록이 시작될 때 그 슬롯으로 간다. 스마트 오브젝트는 지금 점유(claim)만 하므로, 어댑터가 시간 창 예약 테이블을
 *          보관하고 계획에는 예약한 슬롯을 돌려주며, 블록이 시작될 때 게임이 `claimReserved` 로 실제 점유한다(끝나면 `releaseClaim`).
 *          `objectKind` 는 스마트 오브젝트 정의의 id(`<SmartObject id="Bench">`)와 같은 이름이고, 슬롯은 슬롯 하나가 한 번에 한 NPC 입니다.
 *          같은 요청 순서에 늘 같은 답이다. 후보를 슬롯 열쇠(`ScheduleSlotKey` — 씬 오브젝트는 파일 id) 순으로 정렬해 같은 조건이면 먼저 오는 쪽을 고른다(결정성).
 *          예약은 오브젝트가 내려가도(스트리밍 셀 · 데이터 레이어) 남는다 — 열쇠가 파일 id 라 다시 오른 오브젝트가 같은 예약을 받고, 내려가 있는 동안은 예약할 때의 자리로 답한다.
 *          기반 폴더의 층 규칙상 상호작용(Gameplay)이 일정(Actor)을 읽는 방향이라 이 어댑터는 일정 쪽이 아니라 여기에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/IScheduleSlotProvider.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSaveState.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class Scene;
    class SmartObjectComponent;
    struct ScheduleLocation;

    /**
     * @class SmartObjectScheduleSlotProvider
     * @brief 씬의 스마트 오브젝트 슬롯을 일정의 슬롯으로 나눠 주는 제공자입니다. 게임 스레드에서만 부릅니다.
     * @details 일정의 자리(카탈로그 · 요청 · 돌려주는 위치)는 절대라, 로컬인 슬롯 자리를 월드 원점으로 옮겨 견주고 돌려줍니다(`WorldOrigin`).
     */
    class SW_GAME_API SmartObjectScheduleSlotProvider final : public IScheduleSlotProvider
    {
    public:
        /** @brief 슬롯을 찾고 예약한 오브젝트의 정체를 물을 씬 @p scene 입니다(빌린다 — 이 어댑터보다 오래 산다). 씬 없이는 만들 수 없다. */
        explicit SmartObjectScheduleSlotProvider( Scene& scene );

        /** @brief 예약을 모두 지웁니다(점유는 건드리지 않습니다). */
        void clear();
        /**
         * @brief 요청에 지역이 없을 때 돌려주는 위치의 지역입니다. 스마트 오브젝트는 지역을 모르므로, 길찾기가 지역 단위(`AreaGraphSchedulePathing`)라면 게임이 정합니다.
         */
        void setDefaultArea( const hashed_string& area ) { _defaultArea = area; }

        [[nodiscard]] bool reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID ) override;
        void               release( uint32 reservationID ) override;

        /**
         * @brief 예약한 슬롯을 실제로 점유합니다(블록이 시작될 때). 다른 쪽(플레이어)이 그 슬롯을 차지했거나 오브젝트가 사라졌으면 false 이고, 게임은 물러서는 활동을 고릅니다.
         */
        [[nodiscard]] bool claimReserved( uint32 reservationID, const GameObject& npc );
        /** @brief 점유를 비웁니다(블록이 끝날 때). 예약은 그대로이며 `release` 가 지웁니다. 그 NPC 가 점유한 슬롯이 없으면 false 입니다. */
        bool releaseClaim( uint32 reservationID, const GameObject& npc );

        /**
         * @brief 저장한 적 없는 씬이거나 씬이 저장하지 않는 오브젝트(다시 스폰되는 중첩 부품)의 예약이 있으면 안정된 정체가 없어 오류를 남기고 목록을 비웁니다. 사라진 오브젝트의 예약은 적지 않습니다.
         * @details 내려간 오브젝트(스트리밍 셀 · 데이터 레이어)의 예약은 파일 id 참조와 예약할 때의 자리로 적는다.
         */
        void fillState( vector<ScheduleReservationSaveState>& outListReservation ) const override;
        /** @brief 지운 오브젝트의 예약은 버리고, 내려간 오브젝트(`GameObjectResolveResult::ObjectNotLoaded`)의 예약은 파일 id 로 든 채 둡니다 — 그 오브젝트가 오르면 같은 예약이 이어진다. */
        void   restoreState( const vector<ScheduleReservationSaveState>& listReservation ) override;
        size_t getReservationCount() const { return _reservationList.getCount(); }

    private:
        static constexpr int32 kSlotCapacity = 1; ///< 슬롯 하나는 한 번에 한 NPC 다

        /** @brief 후보 슬롯 하나입니다. */
        struct Candidate
        {
            float3          _position{};
            ScheduleSlotKey _slot{};
        };

        /** @brief 슬롯 열쇠 @p slot 의 살아 있는 오브젝트입니다(파일 id 열쇠는 씬에서 지금 오브젝트를 찾는다). 내려갔거나 사라졌으면 nullptr 입니다. */
        GameObject* findSlotObject( const ScheduleSlotKey& slot ) const;
        /** @brief 슬롯의 오브젝트가 오브젝트 없이 들려 있으면(내려간 셀 · 꺼진 레이어, `Scene::isFileIDHeld`) true 입니다. 지운 오브젝트와 갈라 예약을 남길지 정한다. */
        bool isSlotHeld( const ScheduleSlotKey& slot ) const;
        /** @brief 슬롯의 월드 위치(절대)를 구합니다. 오브젝트가 내려갔거나 사라졌으면 false 입니다. */
        bool tryComputeSlotPosition( const ScheduleSlotKey& slot, float3& outPosition ) const;
        /** @brief 정의 id 가 @p kind 인 스마트 오브젝트의 슬롯을 (오브젝트 id, 파일 id, 슬롯) 순으로 모읍니다. 파일 id 가 없던 오브젝트에는 지금 준다(`Scene::getOrAssignFileID`). */
        void collectCandidates( const hashed_string& kind, vector<Candidate>& outListCandidate ) const;
        /** @brief 예약 id 가 가리키는 슬롯의 스마트 오브젝트입니다. 예약이나 오브젝트가 없으면 nullptr 입니다. */
        SmartObjectComponent* findReservedSmartObject( uint32 reservationID, int32& outSlot ) const;

    private:
        Scene&                  _scene;
        GameObjectManager&      _manager; ///< `_scene` 의 오브젝트 매니저(씬이 만들 때 늘 지닌다)
        hashed_string           _defaultArea;
        ScheduleReservationList _reservationList;
    };
} // namespace sw
