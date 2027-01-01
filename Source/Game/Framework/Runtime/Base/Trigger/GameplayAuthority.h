/**
 * @file GameplayAuthority.h
 * @brief 게임플레이 일(볼륨 진입 · 지역 모듈 · 진입 동작 · 상호작용)의 결과를 어느 월드가 정하는지와 그 판정 규칙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class GameplayContext;
    struct ActionContext;

    /**
     * @brief 결과를 어느 월드가 정하는지입니다. 넷 링크가 없는 월드(혼자 하는 게임)는 어느 쪽이든 정한다.
     * @details 언리얼은 트리거 오버랩이 서버 · 클라이언트 양쪽에서 나고 게임 로직이 `HasAuthority()` 뒤에서 서버만 돈다. 그 갈림을 일의 형식마다 값 하나로 둔다
     *          (GameplayAbility `NetExecutionPolicy` 자리). 볼륨 파생은 생성자 인자로, 지역 모듈은 `IZoneBehavior::getAuthority` 로, 상호작용은 데이터
     *          (`InteractionDef::_authority`)로 고른다. 진입 동작(`_onEnter`)은 동작마다 다르므로 서버 일 동작이 함수 안에서 `GameplayAuthorityInfo` 로 스스로 거른다.
     *          `Server` 일 때 클라이언트 월드가 하는 일은 쓰는 쪽이 정한다. 볼륨 · 지역 · 동작은 일하지 않고(서버가 낸 결과를 복제로 받는다), 상호작용은 권한 훅
     *          (`IInteractionAuthority`)에 시작을 묻고 진행 표시만 예측한다. 근접 판정의 `MeleeHitAuthority` 는 따로다. 그쪽은 정책이 아니라 지금 프로세스의
     *          역할(권위 · 예측)을 Engine 층에서 넘기는 값이다.
     *          열거자 차례는 상호작용 데이터가 먼저 쓰던 차례(Local = 0)다.
     */
    ENUM()
    enum class GameplayAuthority : uint8
    {
        Local = 0, ///< 월드마다 정한다 — 그 월드의 로컬 플레이어 화면 일(힌트) · 월드마다 같이 도는 보이는 일 · 이동 시뮬레이션(지역 표면 겉모습 · 물리 필드). 원격 플레이어의 진입을 거르는 것은 쓰는 쪽의 몫이다
        Server,    ///< 서버(와 혼자 하는 게임)가 정한다 — 게임 상태를 바꾸는 일(컷씬 시작 · 저장 · 진행 플래그 · 문 열림)
    };

    /**
     * @struct GameplayAuthorityInfo
     * @brief 판정 자리 규칙 한 벌입니다 — 활성자 볼륨(`TriggerComponent`) · 지역 모듈 · 진입 동작이 같이 쓴다(언리얼 `HasAuthority()` 자리).
     */
    struct SW_GAME_API GameplayAuthorityInfo
    {
        /** @brief 월드 @p manager 가 @p authority 의 일을 정하면 true 입니다. Server 는 넷 링크가 클라이언트인 월드에서 거짓이고, Local 과 넷 링크가 없는 월드(혼자 하는 게임)는 늘 참이다. */
        [[nodiscard]] static bool hasAuthority( GameplayAuthority authority, const GameObjectManager& manager );
        /**
         * @brief 실행기가 동작이 손댈 오브젝트(이펙트를 걸 대상 · 파괴할 물체 · 옮길 개체)를 문맥에 넣습니다. 비면 대상을 다루는 동작은 실패다.
         */
        static void setActionTarget( GameplayContext& context, GameObject* pTarget );
        /**
         * @brief 대상 칸입니다. @p authority 의 일을 대상의 월드가 정할 때만 돌려줍니다. 대상 칸을 읽는 길은 이것 하나다 — 동작마다 판정 자리를 적지 않으면 대상을 얻지 못한다.
         * @details 게임 상태(진행 · 능력 · 소지품 · 오브젝트의 생성과 파괴)를 바꾸면 `Server`, 이동 시뮬레이션 · 회로 시뮬레이션 · 화면처럼 월드마다 같이 도는 일이면 `Local` 이다.
         */
        [[nodiscard]] static GameObject* findActionTarget( const ActionContext& context, GameplayAuthority authority );
        /**
         * @brief 서버만 하는 동작(저장 · 연출 · 대화 · 날씨 · 퀘스트)이 바꿀 월드입니다. 대상 칸이 비었거나 이 월드가 클라이언트면 nullptr 이고, 동작은 실패를 돌려준다.
         * @details 판정 자리는 동작이 스스로 본다(언리얼 GameplayAbility `NetExecutionPolicy` ServerOnly 자리). 월드는 대상 칸(들어온 활성자)으로 안다.
         */
        [[nodiscard]] static GameObjectManager* findServerWorld( const ActionContext& context );
    };
} // namespace sw
