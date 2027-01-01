/**
 * @file IGameFlagsOwner.h
 * @brief 씬의 플래그(`GameFlags`)를 가진 컴포넌트가 내보내는 리플렉션 인터페이스입니다. 아래 층(볼륨 · 캐릭터)이 판 상태 · 플레이어 상태 형식을 모른 채 범위(`FlagScope`)로 플래그를 찾습니다.
 * @details 판 상태(`GameStateComponent`)는 게임플레이 층(맨 위)이라 바닥 층의 트리거가 include 할 수 없다. 플래그 조건 · 동작은 바닥(Base/Condition)에 있으므로
 *          "플래그를 가진 것" 도 여기에 두고 위 층이 포트 멤버로 내보낸다 — 언리얼에서 게임 코드가 인터페이스(`UInterface`)로 저장 객체를 찾는 자리다.
 *          예전에는 리플렉션 베이스(`Component` 파생)가 등록 때 레지스트리 칸에 손으로 올랐다 — 지금은 형식의 인터페이스 표가 레지스트리 인터페이스 칸에 저절로 올린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class GameObject;
    class GameObjectManager;

    /**
     * @class IGameFlagsOwner
     * @brief 열린 판의 플래그를 범위마다 내는 계약입니다. 내보내는 컴포넌트(`PROPERTY( Interface = IGameFlagsOwner )`)는 씬을 훑지 않고 레지스트리에서 찾힌다
     *        (`ComponentRegistry::getAllInterfaces<IGameFlagsOwner>()`).
     */
    REFLECT( Interface, Category = "Framework", DisplayName = "Game Flags Owner", Tooltip = "Contract of the components that own the scene's world, party and player flags" )
    struct SW_GAME_API IGameFlagsOwner
    {
        REFLECT_BODY();

        virtual ~IGameFlagsOwner() = default;

        /**
         * @brief 범위 @p scope 의 플래그 표입니다. 판이 아직 열리지 않았거나 @p pSubject 의 몫이 없으면(플레이어가 아니다) nullptr 입니다.
         * @param pSubject 누구의 몫인지입니다(폰이나 조종자 오브젝트). `World` 는 보지 않는다.
         */
        [[nodiscard]] virtual GameFlags* findOpenFlags( FlagScope scope, const GameObject* pSubject ) = 0;
        /** @brief 열린 판의 표를 범위를 가리지 않고 모두 @p outListFlags 에 잇습니다(판 · 파티마다 · 플레이어마다). 판이 열리지 않았으면 잇지 않습니다. 게임 스레드의 틱 밖에서만 부른다. */
        virtual void collectOpenFlags( vector<GameFlags*>& outListFlags ) = 0;

        /**
         * @brief @p flag 가 사는 표입니다. 어느 표인지를 고르는 자리는 이것 하나이고, 선언한 범위(`FlagRegistry::findScope`)로 고릅니다.
         * @details 선언이 빠진 플래그 · @p pSubject 의 몫이 없는 플래그면 nullptr 이다. 쓰기 권한은 보지 않는다 — 게임 데이터의 식 · 동작은 `GameConditions::findFlags` · `findWritableFlags` 로 묻는다.
         */
        [[nodiscard]] GameFlags* findScopedFlags( const FlagName& flag, const GameObject* pSubject );

        /**
         * @brief 씬 @p pManager 의 판을 연 소유자입니다. 없으면 nullptr 입니다.
         * @details 열린 소유자가 둘 이상이면 오류를 남기고 nullptr 이다 — 어느 플래그에 적을지를 등록 순서로 고르지 않는다(하위 레벨이 둘째 소유자를 연 경우).
         */
        [[nodiscard]] static IGameFlagsOwner* findOpenOwner( const GameObjectManager* pManager );
        /** @brief 플래그를 쓸 소유자입니다. 넷 클라이언트의 월드면 nullptr 입니다 — 플래그는 서버가 정하고, 코드가 플래그를 쓰는 자리는 이것으로 찾는다. */
        [[nodiscard]] static IGameFlagsOwner* findWritableOwner( const GameObjectManager* pManager );
        /** @brief `findWritableOwner` 의 월드 플래그입니다. 그 소유자가 없으면 nullptr 입니다. */
        [[nodiscard]] static GameFlags* findWritableWorldFlags( const GameObjectManager* pManager );
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `findOpenFlags` · `collectOpenFlags` 로 플래그 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IGameFlagsOwner )` 를 붙인
     *        `GameFlagsOwnerPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct GameFlagsOwnerPort final : IGameFlagsOwner
    {
        explicit GameFlagsOwnerPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] GameFlags* findOpenFlags( FlagScope scope, const GameObject* pSubject ) override { return _owner->findOpenFlags( scope, pSubject ); }
        void                     collectOpenFlags( vector<GameFlags*>& outListFlags ) override { _owner->collectOpenFlags( outListFlags ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
