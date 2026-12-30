/**
 * @file InputUsers.h
 * @brief 입력 사용자마다의 입력 맵과 짝지은 장치를 드는 `InputUsers` 를 선언합니다(로컬 멀티).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputClaimList.h"

namespace sw
{
    class InputMap;
    class InputSubsystem;

    /**
     * @class InputUsers
     * @brief 이 컴퓨터의 입력 사용자들입니다(유니티 `InputUser` · 언리얼 로컬 플레이어마다의 Enhanced Input 자리). 사용자 0 의 맵은 늘 있고, 로컬 멀티를 열면 사람마다 맵과 장치를 둡니다.
     * @details 사용자 0 은 통합 맵(`InputSubsystem::getInputMap`)이고 키보드 · 마우스와 남는 패드를 쓴다. 사용자 1 부터는 패드로 읽는다.
     */
    class SW_API InputUsers
    {
    public:
        /** @brief 로컬 사용자의 최대 수입니다(패드 슬롯 수와 같다). */
        static constexpr uint32 kMaxUsers = kMaxGamepadSlot;

        /** @param input 맵이 장치를 읽을 주인입니다. 이 객체보다 오래 살아야 합니다. */
        explicit InputUsers( InputSubsystem& input );
        ~InputUsers();
        InputUsers( const InputUsers& )            = delete;
        InputUsers& operator=( const InputUsers& ) = delete;

        /** @brief 사용자 0 의 맵을 만듭니다(`InputSubsystem::initialize`). */
        void createPrimaryMap();
        /** @brief 맵 · 짝 · 공유 레이어를 모두 버리고 낸 구독을 무효로 합니다. */
        void clear();

        /**
         * @brief 로컬 멀티를 엽니다 — 사용자 @p userCount 명(2 ~ `kMaxUsers`)마다 장치를 짝지은 입력 맵을 둡니다.
         * @details 사용자 1 부터는 통합 맵의 정의(재배치한 키 · 켠 레이어 · 기본 바인딩)를 베끼고 플레이어 설정을 함께 쓴다. 통합 맵에만 쌓은 레이어(주 사용자 폰의 것)는 베끼지 않는다.
         *          짝은 연결된 패드가 나타날 때 짓고(`InputUserDevices::pairDevices`) 끊겨도 남는다. 베낀 뒤 통합 맵의 정의를 바꿔도 다른 사용자의 맵은 그대로다.
         * @return 사용자 수가 범위 밖이거나 이미 열렸거나 통합 맵이 파일을 읽지 않았으면 알리고 false 입니다(아무것도 열지 않는다).
         */
        [[nodiscard]] bool open( uint32 userCount );
        /** @brief 로컬 멀티를 닫습니다. 통합 맵이 다시 모든 장치를 읽습니다. 열지 않았으면 아무것도 하지 않습니다. */
        void close();
        /** @brief 짝이 없는 사용자에게 연결된 패드를 짝짓고 맵에 알립니다. 닫혔으면 아무것도 하지 않습니다. */
        void pairDevices();
        /**
         * @brief 레이어를 모든 사용자의 맵에 넣습니다(`InputMap::pushLayer`) — 컷씬 막기 · 미니게임 문맥처럼 사람마다가 아니라 게임 전체의 것. 나중에 여는 사용자의 맵에도 넣습니다.
         * @details 주 사용자의 맵에만 넣으면 분할 화면의 다른 사람은 컷씬 동안 움직이고, 넣은 채 사용자를 열면 사본이 남아 풀 곳이 없다.
         */
        [[nodiscard]] Subscription pushSharedLayer( const hashed_string& layer, bool bBlockLower = false );
        /** @brief 레이어를 모든 사용자의 맵에서 켜 둡니다(`InputMapLayerStack::enable`). 나중에 여는 사용자의 맵에서도 켭니다. */
        [[nodiscard]] Subscription enableSharedLayer( const hashed_string& layer );

        /** @brief 모든 사용자의 맵을 이번 프레임 입력으로 갱신합니다(`InputSubsystem::beginFrame` 이 부른다). */
        void updateMaps( float32 deltaSeconds );
        /** @brief 모든 사용자의 맵에서 이번 프레임의 순간 값을 숨깁니다(`InputSubsystem::hideFrameEdges` 가 부른다). */
        void hideFrameEdges();
        /** @brief `hideFrameEdges` 가 숨긴 값을 되돌립니다. */
        void restoreFrameEdges();

        /** @brief 사용자 0 의 맵입니다(`createPrimaryMap` 뒤에만 부른다). */
        InputMap&       getPrimaryMap() { return *_listMap.front(); }
        const InputMap& getPrimaryMap() const { return *_listMap.front(); }
        /** @brief 사용자 @p userIndex 의 입력 맵입니다. 열리지 않은 사용자는 nullptr 입니다. */
        InputMap* findMap( uint32 userIndex ) { return userIndex < _listMap.size() ? _listMap[userIndex].get() : nullptr; }
        /** @brief 로컬 멀티가 열렸으면 그 사용자 수, 아니면 1 입니다. */
        uint32 getCount() const { return isOpen() ? static_cast<uint32>( _listDevices.size() ) : 1u; }
        /** @brief 로컬 멀티가 열렸으면 true 입니다. */
        bool isOpen() const { return _listDevices.empty() == false; }
        /**
         * @brief 사용자 @p userIndex 가 지금 입력을 낼 장치를 쥐었으면 true 입니다(사용자 0 은 키보드 · 마우스가 있어 늘 true).
         * @details 짝은 패드가 끊겨도 남아(`open`) 짝만으로는 자리를 비웠는지 모른다. 유니티 `PlayerInput.hasMissingRequiredDevices` 와 같은 물음이다.
         */
        [[nodiscard]] bool isConnected( uint32 userIndex ) const;
        /** @brief 사용자 @p userIndex 가 패드 @p padIndex 를 쓰면 true 입니다. 로컬 멀티가 닫혔으면 사용자 0 이 모든 패드를 씁니다. */
        bool usesGamepad( uint32 userIndex, uint32 padIndex ) const;

    private:
        /** @brief 모든 사용자의 맵에 건 레이어 하나입니다. */
        struct SharedLayer
        {
            hashed_string        _layer{};
            vector<Subscription> _listMapLayer{}; ///< 맵마다 건 구독(닫힌 사용자의 것은 무효다)
            bool                 _bStacked{ false };
            bool                 _bBlockLower{ false };
        };

        /** @brief 공유 레이어 @p shared 를 @p map 에 겁니다. */
        static void applySharedLayer( SharedLayer& shared, InputMap& map );
        /** @brief 공유 레이어를 지금 있는 모든 맵에 걸고 구독을 냅니다. */
        Subscription addSharedLayer( SharedLayer shared );

    private:
        InputSubsystem&              _input;
        vector<unique_ptr<InputMap>> _listMap;          ///< 사용자마다의 맵. 0 번이 통합 맵이고, 닫혔으면 하나다
        vector<InputUserDevices>     _listDevices;      ///< 사용자마다 짝지은 장치. 닫혔으면 비었다
        vector<uint32>               _listConnectedPad; ///< `pairDevices` 가 프레임마다 채우는 버퍼(재사용)
        InputClaimList<SharedLayer>  _sharedLayers;     ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };
} // namespace sw
