/**
 * @file GimmickUtil.h
 * @brief 장치 컴포넌트가 함께 쓰는 주인 없는 도구입니다. 오브젝트의 몸(콜라이더와 그래픽) · 상호작용을 켜고 끄고, 아이템을 주고, 연출 신호를 내고, 피해를 줍니다.
 * @details 피해는 단일 경로다. 대상이 기믹 트리거를 가지고 있으면 그 트리거의 Damage 입력에 넣고(폭발 연쇄가 쓴다), 체력은 엔진 맞음 길
 *          (`CharacterHitResult::deliverHit` → `GameObjectEvents::_hitReceived`, `HitInfo::_type` = 피해 종류)로 깎는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class Component;
    class FractureBaseComponent;
    class GameObject;
    class GameObjectManager;
    class TagContainer;

    /** @struct GimmickUtil */
    struct SW_GAME_API GimmickUtil
    {
        static constexpr float32 kFragmentEdgeScale = 0.5f; ///< 파편 · 폭격 폭발이 반경 끝에서 주는 피해 비율

        /**
         * @brief 폭발 중심에서 @p distance 떨어진 곳의 피해 배율입니다. 중심 1 에서 반경 끝 @p edgeScale 까지 선형입니다(언리얼 `ApplyRadialDamageWithFalloff` 의 MinimumDamage).
         * @details 반경 안인지는 부르는 쪽이 먼저 본다. @p radius 는 0 보다 커야 합니다.
         */
        static float32 computeBlastScale( float32 distance, float32 radius, float32 edgeScale ) { return 1.0f - ( 1.0f - edgeScale ) * distance / radius; }

        /**
         * @brief 오브젝트의 몸(장치 논리 컴포넌트와 @p pKeep 을 뺀 모든 컴포넌트)을 켜고 끕니다. 무너진 발판이나 먹은 아이템 상자를 숨기고 복원할 때 씁니다.
         * @details 꺼진 콜라이더는 겹침에 포함되지 않고, 꺼진 그래픽은 그려지지 않는다. 틱 중이면 틱 뒤로 미룬다.
         */
        static void setBodyActive( GameObject& object, bool bActive, const Component* pKeep );
        /** @brief 캐릭터 · 강체 몸의 속도입니다. 둘 다 없으면 비어 있습니다. 밟기 · 차기 · 두들기기가 씁니다. */
        [[nodiscard]] static optional<float3> findBodyVelocity( const GameObject& object );
        /** @brief 몸을 @p velocity 로 쏩니다(캐릭터 `launch`, 강체 선속도). 몸이 없으면 아무것도 하지 않습니다. */
        static void launchBody( GameObject& object, const float3& velocity );
        /** @brief 오브젝트의 `InteractableComponent` 를 켜고 끕니다. 다 쓴 채집 지점에 씁니다. 상호작용하는 쪽이 병렬 틱에서 읽으므로 틱 중이면 틱 뒤로 미룹니다. */
        static void setInteractableEnabled( GameObject& object, bool bEnabled );
        /**
         * @brief @p target 이 받을 가방(`IItemCollector::findForTarget` — 자신 또는 폰을 쥔 조종자)에 @p item × @p count 를 모두 넣습니다. 아이템 상자 · 채집 지점이 씁니다.
         * @details 받는 쪽이 그 가방 하나라 이벤트를 거치지 않고 계약으로 직접 넣는다(언리얼 Lyra 의 픽업이 `AddItemDefinition` 을 직접 부르는 자리). 가방은 다른 오브젝트의 상태라
         *          게임 스레드(틱 밖)에서 부른다. 받는 쪽이 없거나 거절하면(가방 없음 · 자리 없음) 아무것도 넣지 않고 경고를 남긴 뒤 false — 주는 쪽은 아이템을 소비하지 않는다.
         */
        [[nodiscard]] static bool giveItem( const GameObject& giver, const GameObject& target, const hashed_string& item, int32 count );
        /**
         * @brief @p tags 를 모두 가진 켜진 오브젝트(@p excludeObjectID 제외) 가운데 @p origin 에서 가장 가까운 것까지의 거리입니다. 그런 것이 없으면 비어 있습니다.
         * @details 능력 문과 회로의 Proximity 노드가 씁니다. @p bPlanar 면 Z 를 뺀 2D 거리이고, @p inoutListTagged 는 태그 색인의 답을 받는 재사용 버퍼입니다.
         */
        [[nodiscard]] static optional<float32> findNearestTaggedDistance( const GameObjectManager& manager, const TagContainer& tags, const float3& origin, uint64 excludeObjectID,
                                                                          bool bPlanar, vector<GameObject*>& inoutListTagged );
        /**
         * @brief @p source 에서 연출 신호 @p cue 를 냅니다. 공포 트리거 · 폭발 · 파괴 단계가 씁니다. @p target 은 신호를 부른 쪽(트리거에 들어온 몸)이고 없으면 빈 핸들입니다.
         * @details 연출(프리팹 · 소리 · 카메라 흔들림)은 어빌리티 게임플레이 큐와 같은 표(카탈로그 `<AbilityCue tag="<큐 이름>">`)와 클라이언트 창구(`IAbilityCueSink`)로 바로 낸다 —
         *          언리얼 GameplayCueManager 가 GAS 밖 큐(`ExecuteGameplayCue_NonReplicated`)도 같은 표로 받는 자리. 표에 없는 큐는 연출 없이 이벤트만 나간다.
         *          받는 쪽이 여럿일 수 있어(게임 규칙 · 시퀀서 · 퀘스트) `GimmickCueEvent` 도 "game" 채널에 낸다(퀘스트 일지 `QuestLogComponent` 가 받는다).
         */
        static void sendCue( const GameObject& source, const hashed_string& cue, const float3& position, float32 magnitude, GameObjectHandle target = GameObjectHandle{} );
        /**
         * @brief @p target 에 @p amount 만큼 피해를 줍니다. 아무 스레드에서 불러도 됩니다.
         * @details 틱 중이면 틱 뒤의 게임 스레드로 미룬다. 병렬 틱에서 다른 오브젝트의 트리거에 바로 넣으면, 그 트리거가 이번 틱에 처리할지 다음 틱에 처리할지가
         *          스케줄에 달려서 결과가 결정적이지 않다. 연쇄 폭발과 롤백에서 문제가 된다. 미루면 항상 다음 틱에 처리한다.
         */
        static void applyDamage( const GameObject& target, const GameObject* pSource, const hashed_string& type, float32 amount );
        /**
         * @brief 폭발이 공기에 주는 것(반경 안의 방사형 힘장 충격, 연막 구멍)을 냅니다. 게임 스레드, 틱 밖에서 부릅니다.
         * @param windSpeed 중심의 바깥쪽 속도 변화(m/s, 음수면 흡인)입니다. 0 이면 힘장은 게시하지 않고 연막만 걷습니다.
         */
        static void publishBlast( GameObjectManager& manager, const float3& center, float32 radius, float32 windSpeed );
        /** @brief 파괴 컴포넌트를 그 경계 구 크기의 폭발로 중심에서 깹니다. 조각을 깎아 내거나 통째로 부술 때 씁니다(폭발 드럼통 · 부서지는 엄폐물). */
        static void breakAtCenter( FractureBaseComponent& fracture, const float3& center, float32 strain, float32 impulse );
    };
} // namespace sw
