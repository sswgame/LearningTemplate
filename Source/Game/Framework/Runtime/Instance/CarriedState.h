/**
 * @file CarriedState.h
 * @brief 월드 이동(`WorldSubsystem`)이 떠나는 씬에서 도착한 씬으로 데려가는 상태입니다 — 진행(판 · 파티 플래그와 시계)과 플레이어(조종자 · 폰).
 * @details 언리얼은 끊김 없는 이동에서 `APlayerState::CopyProperties` 와 `GetSeamlessTravelActorList` 로, 유니티는 `DontDestroyOnLoad` 로 한다. 여기는 도착한 씬이 자기 플레이어를 가지므로
 *          오브젝트가 아니라 컴포넌트 상태(`ComponentStateCodec`)만 얹는다 — 두 씬의 플레이어를 하나로 합치는 규칙이 필요 없다.
 *          shortcut: 상태 코덱이 없는 컴포넌트의 `RuntimeState` 칸(예: 체력)은 옮기지 않는다. 그 칸도 데려가야 하면 그 컴포넌트에 코덱을 단다(`SW_COMPONENT_STATE_CODEC`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    enum class TeleportType : uint8; // Engine/World/Object/Component/SceneComponent.h

    class GameObject;
    class GameObjectManager;

    /** @brief 데려가는 상태 한 묶음입니다. 떠날 때 뜨고(`capture`) 도착한 뒤 한 번 얹습니다(`apply`). 게임 스레드 · 틱 밖에서만 부릅니다. */
    class SW_GAME_API CarriedState
    {
    public:
        CarriedState();

        /**
         * @brief 떠나는 씬 @p manager 에서 고른 것을 뜹니다(앞의 것은 버린다). 그 씬에 판 상태나 플레이어가 없으면 데려갈 것이 없을 뿐이다.
         * @return 쓰지 못한 것이 있으면 오류를 남기고 false 이며 비어 있습니다.
         */
        [[nodiscard]] bool capture( const GameObjectManager& manager, bool bProgress, bool bPlayer );
        /**
         * @brief 뜬 것을 도착한 씬 @p manager 에 얹습니다. 폰은 도착한 씬에서 서 있던 자리에 그대로 둡니다.
         * @param teleport `ResetPhysics` 면 멈춰 세우고, `TeleportPhysics` 면 떠날 때의 속도를 잇습니다(달려 들어가는 전환).
         * @return 받을 판 상태 · 플레이어 번호가 없거나 읽지 못한 것이 있으면 그것마다 오류를 남기고 false 입니다(나머지는 얹는다).
         */
        [[nodiscard]] bool apply( GameObjectManager& manager, TeleportType teleport ) const;
        /**
         * @brief 씬 @p manager 의 플레이어 폰을 @p entrance 의 자리와 바라보는 쪽에 세웁니다.
         * @details 바로 다시 쓰지 않게, 세운 사람을 그 씬의 전환 포탈(`TeleportTriggerComponent`)마다 도착할 사람으로 알린다 — 입구가 돌아가는 포탈 안에 있어도 되돌아가지 않는다.
         * @param pTraveler 이동한 플레이어의 폰이나 조종자 오브젝트입니다. nullptr 이면 모두 세웁니다(씬을 바꾼 이동).
         * @param teleport `ResetPhysics` 면 멈춰 세우고, `TeleportPhysics` 면 몸이 보던 쪽과 입구가 바라보는 쪽의 차이만큼 속도와 시선을 함께 돌려 잇습니다(`GameObjectManager::traverseLink`).
         * @return 자리(씬 컴포넌트)가 없거나 @p pTraveler 가 폰을 쥔 플레이어가 아니면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool placePlayersAt( GameObjectManager& manager, const GameObject& entrance, const GameObject* pTraveler, TeleportType teleport );

    private:
        /** @brief 플레이어 하나가 보던 파티 플래그(`FlagScope::Party`)입니다. 파티의 표에 있든 파티가 없어 플레이어의 표에 있든 같다. */
        struct CarriedPartyFlags
        {
            uint32        _playerIndex{ 0 };
            vector<uint8> _flagBytes;
        };
        /** @brief 플레이어 하나입니다. 오브젝트 id 는 바이트에 실린 참조를 도착한 씬의 것으로 옮기는 데 쓴다. */
        struct CarriedPlayer
        {
            uint32        _playerIndex{ 0 };
            uint64        _controllerID{ 0 };
            uint64        _pawnID{ 0 }; ///< 쥔 폰이 없었으면 0
            vector<uint8> _controllerState;
            vector<uint8> _pawnState;
        };

        [[nodiscard]] bool applyProgress( const GameObjectManager& manager ) const;
        [[nodiscard]] bool applyPlayer( const GameObjectManager& manager, const CarriedPlayer& player, TeleportType teleport ) const;
        /** @brief 파티 플래그를 그 플레이어가 도착한 씬에서 보는 표(파티의 것, 파티가 없으면 제 것)에 얹습니다. 플레이어 상태를 얹은 뒤에 부른다 — 그것이 플레이어의 표를 통째로 바꾼다. */
        [[nodiscard]] bool applyPartyFlags( const GameObjectManager& manager, const CarriedPartyFlags& party ) const;

    private:
        vector<uint8>             _flagBytes;
        vector<uint8>             _clockBytes;
        vector<CarriedPartyFlags> _listPartyFlags;
        vector<CarriedPlayer>     _listPlayer;
        uint8                     _bProgress : 1; ///< 진행을 떴다(빈 플래그도 상태다)
        [[maybe_unused]] uint8    _reserved  : 7;
    };
} // namespace sw
