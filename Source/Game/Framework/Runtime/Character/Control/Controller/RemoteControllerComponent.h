/**
 * @file RemoteControllerComponent.h
 * @brief 원격 조종자입니다. 네트워크로 받은 의도를 냅니다. 의도는 네트워크 키트가 틱마다 넣어 주는 값(`receiveIntent`)이고 조종자가 사본을 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/KeyedRingBuffer.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RemoteControllerComponent
     * @brief 서버(또는 롤백 피어)의 폰을 상대 연결의 의도로 몹니다. 조종 시스템 틱마다 받아 둔 상대 틱을 모두 읽어 하나의 의도로 냅니다.
     * @details - 결정: 받은 의도는 조종자가 사본으로 소유합니다(틱 링, `kReceiveCapacity`). 예전에는 네트워크 키트의 받는 버퍼를 빌려 읽었는데,
     *            서버의 버퍼는 연결 목록(`vector`) 원소라 연결이 늘면 주소가 바뀌어 빌린 포인터가 매달렸다. 이제 키트는 틱마다 꺼낸 의도
     *            (`ReplicationServer::popIntent`, 입력 창 바이트를 `ControlIntent::read`)를 `receiveIntent` 로 넣기만 한다.
     *          - 상대 틱(네트 고정 틱)과 조종 시스템 틱(프레임)은 걸음이 다르다. 프레임에 새 틱이 없으면 마지막 의도를 되풀이하고(발동 칸은 지운 채 — 한 번 누름이 두 번 되지 않게),
     *            여러 틱이 쌓였으면 마지막 틱의 값에 그 사이의 발동 사건을 모아 낸다(사건마다 자기 시선 · 보던 시각). 누르고 있음은 마지막 틱의 것이라 틱마다의 판정(사격)에는 쓰지 않는다 — 걸음이 꺼낸 의도를 쓴다. 읽을 범위 안에 빠진 틱만 "못 받은 틱" 으로 센다.
     *          - 네트워크 형식은 의도 하나(`ControlIntent::write`, 양자화)라서 로컬 조종자가 낸 값(조종 시스템이 `quantize` 한 값)과 같은 값으로 움직인다.
     *          언리얼 서버의 `ServerMove` 가 받은 `FSavedMove` 로 폰을 움직이는 것, 유니티 Netcode 에서 서버가 `ICommandData` 를 읽는 것에 해당합니다.
     *          - 데이터로 놓지 못한다(`NotPlaceable` — 이름 생성 함수가 없어 "Add Component" 메뉴에 없고 씬 · 프리팹 읽기는 오류 `ObjectStateSerializer.ComponentNotPlaceable` 로 만들지 않는다).
     *            연결 id 가 필수라 `spawnForConnection` 한 길로만 선다(언리얼도 `PlayerController` 는 레벨에 놓지 않고 접속이 세운다).
     */
    REFLECT( NotPlaceable, Category = "Control", DisplayName = "Remote Controller", Tooltip = "Drives the pawn with control intents received over the network" )
    class SW_GAME_API RemoteControllerComponent : public ControllerComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 받아 둘 수 있는 틱 수입니다. 읽을 틱보다 이만큼 앞서 온 의도는 앞 칸을 덮습니다. */
        static constexpr int32 kReceiveCapacity = 64;

        explicit RemoteControllerComponent( GameObject& owner );
        ~RemoteControllerComponent() override = default;

        /**
         * @brief 연결 @p connectionID 의 원격 조종자를 오브젝트 @p objectName 로 세워 @p pawn 을 쥐게 합니다 — 원격 조종자를 세우는 정본 길이다(언리얼 서버가 접속마다
         *        `PlayerController` 를 세워 `NetConnection` 을 주는 자리). 연결 id 가 필수 인자라 소유(`PawnComponent::findInputConnection`)가 늘 잡힌다.
         * @return 세운 조종자입니다. 연결 id 가 음수거나 오브젝트를 세우지 못하면 오류를 남기고 nullptr 입니다(오브젝트를 남기지 않는다). 게임 스레드 · 틱 밖에서 부른다.
         */
        [[nodiscard]] static RemoteControllerComponent* spawnForConnection( GameObjectManager& manager, const hashed_string& objectName, int32 connectionID, PawnComponent& pawn );
        /**
         * @brief 이미 있는 오브젝트 @p object(플레이어 상태를 든 것)에 연결 @p connectionID 의 원격 조종자를 붙입니다. 폰은 부르는 쪽이 `possess` 로 줍니다.
         * @return 연결 id 가 음수거나 붙이지 못하면 오류를 남기고 nullptr 입니다. 게임 스레드 · 틱 밖에서 부른다.
         */
        [[nodiscard]] static RemoteControllerComponent* attachForConnection( GameObject& object, int32 connectionID );
        /**
         * @brief @p object 가 원격 연결 몫으로만 세운 플레이어면 true 입니다(원격 조종자는 있고 로컬 조종자 `PlayerControllerComponent` 는 없다).
         * @details 넷 서버는 씬의 플레이어 오브젝트에도 원격 조종자를 덧붙이므로(협동 자리) 원격 조종자 유무만으로는 가리지 못한다.
         */
        [[nodiscard]] static bool isRemoteOnlyPlayer( const GameObject& object );
        /** @brief 이 조종자를 다른 연결이 맡습니다(조종 연결이 끊겨 다음 클라이언트가 맡음). 음수 id 는 오류를 남기고 거절합니다. */
        void transferToConnection( int32 connectionID ) { setInputConnection( connectionID ); }
        /** @brief 정본 길(`spawnForConnection`)을 지나지 않고 코드가 `addComponent` 로 바로 붙여 연결이 없는 원격 조종자면 오류를 남깁니다(데이터로 놓는 길은 `NotPlaceable` 이 막는다 — 소유가 없으면 그 폰의 연결 대상 기능이 멈춘다). */
        void onBeginPlay() override;

        void produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent ) final;

        /** @brief 상대 틱 @p tick 의 의도를 넣습니다(사본). 이미 읽은 틱(`_nextInputTick` 앞)은 버립니다. 같은 틱을 다시 넣으면 나중 값이 남습니다. */
        void receiveIntent( uint32 tick, const ControlIntent& intent );
        /**
         * @brief 떠난 연결을 놓습니다 — 받아 둔 의도를 모두 잊어 마지막 의도 되풀이가 멈추고, 연결 번호도 놓습니다. 쥔 폰은 다음 연결이 맡을 때까지(`transferToConnection`) 그대로 쥡니다.
         * @details 의도만 잊고 번호를 두면, 같은 번호로 들어온 다음 사람이 앞사람의 플레이어로 찾혀 그 사람의 개인 상태(플래그)를 받는다.
         */
        void releaseConnection();
        /** @brief 다음에 읽을 상대 틱입니다(연결이 정한 상대 틱 ↔ 이 씬 틱 대응). */
        void setNextInputTick( uint32 tick ) { _nextInputTick = tick; }

    private:
        PROPERTY( NoSave )
        KeyedRingBuffer<ControlIntent> _received; ///< 받은 의도(사본). 읽은 틱은 지운다
        PROPERTY( NoSave )
        ControlIntent _lastIntent; ///< 마지막으로 받은 의도(발동 비트는 지운 채)
        PROPERTY( NoSave )
        uint32 _nextInputTick; ///< 다음에 읽을 상대 틱. 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
        PROPERTY( NoSave )
        uint8 _bHasLastIntent : 1;
        PROPERTY( NoSave )
        uint8 _bReleased : 1; ///< 연결을 놓은 적이 있다 — 번호가 없어도 정본 길로 세운 것이다(`onBeginPlay`)
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _missingTickCount;
    };
} // namespace sw
