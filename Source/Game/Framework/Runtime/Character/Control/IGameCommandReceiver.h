/**
 * @file IGameCommandReceiver.h
 * @brief UI 가 낸 게임 상태 명령(인벤토리 조작 · 제작 · 구매)을 받는 컴포넌트가 내보내는 리플렉션 인터페이스와, 명령 입구를 지났다는 증표입니다. 리플레이 재생이 기록된 명령을 이 계약으로 다시 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class ControlSystem;

    /**
     * @brief 명령 입구를 지났다는 증표(패스키)입니다. `ControlSystem` 만 만든다(라이브는 `acceptCommand` 가 허락한 뒤 적용 함수에, 재생은 기록된 명령을 `receiveCommand` 에 넘길 때).
     * @details 게임 상태(가방)를 바꾸는 쓰기 API 는 이 증표를 받는다. 그래서 화면 · 개발 명령이 입구를 거치지 않고 상태를 바꾸는 길은 컴파일되지 않는다.
     *          복사 · 보관이 막혀(`PassKey`) 한 번 받은 증표로 나중에 다시 바꾸지 못한다.
     *          언리얼 GAS 가 상태 변경을 서버 권한(`HasAuthority`) 안으로 모으고 유니티 Netcode 가 ServerRpc 로만 받는 자리를 형식으로 옮긴 것이다.
     */
    using AcceptedGameCommand = OwnerKey<ControlSystem>;

    /**
     * @class IGameCommandReceiver
     * @brief 오브젝트 하나가 받는 게임 상태 명령의 계약입니다. 명령을 내는 쪽은 `ControlSystem::acceptCommand` 에서 허락 · 기록과 증표를 받은 뒤 상태를 바꾸고,
     *        재생은 기록된 틱에 같은 바이트를 증표와 함께 `receiveCommand` 로 넘깁니다(화면을 거치지 않는다).
     * @details 언리얼 데모 녹화가 서버 RPC 결과를 싣는 자리, 락스텝 게임의 틱에 묶은 명령 큐 자리다. 오브젝트마다 받는 쪽은 첫 포트 하나다(`GameObject::findInterface`).
     */
    REFLECT( Interface, Category = "Control", DisplayName = "Game Command Receiver", Tooltip = "Component that applies recorded game state commands (inventory, purchases) during replay" )
    struct SW_GAME_API IGameCommandReceiver
    {
        REFLECT_BODY();

        virtual ~IGameCommandReceiver() = default;

        /** @brief 기록된 명령 하나(`acceptCommand` 에 넘긴 바이트)를 적용합니다. 읽지 못하면 알리고 아무것도 바꾸지 않습니다. */
        virtual void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted ) = 0;
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `receiveCommand` 로 명령 받기 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IGameCommandReceiver )` 를 붙인
     *        `GameCommandReceiverPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다). 증표는 그대로 넘어가 주인이 쓰기 API 에 건넨다.
     */
    template <typename TOwner>
    struct GameCommandReceiverPort final : IGameCommandReceiver
    {
        explicit GameCommandReceiverPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted ) override { _owner->receiveCommand( reader, accepted ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
