/**
 * @file WorldSeed.h
 * @brief 서버가 숨기는 난수 씨앗(`WorldSeed`)입니다. 게임 규칙의 결정적 난수는 Core `DeterministicRandom32` 를 그대로 쓴다(수열 · 가중치 고르기 · 섞기 · 씨앗 0 거절). 좌표 해시는 `RandomMix::hashCoord`(Core) 입니다.
 * @details 난수 · 해시 헤더(`DeterministicRandom32.h` · `RandomMix.h`)는 내보내지 않는다. 쓰는 파일이 직접 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"

namespace sw
{
    class Component;
    class GameObjectManager;
    struct SceneNetContext;

    /**
     * @class WorldSeed
     * @brief 규칙 난수의 씨앗입니다 — 클라이언트가 미리 돌려 보면 안 되는 난수(탄 퍼짐 · 다음 안전 구역 · 전리품)의 씨앗을 어디서 얻는지 형식이 정합니다.
     * @details 정해진 값을 서버와 클라이언트가 함께 알면 클라이언트가 서버의 수열을 그대로 돌려 퍼짐을 되받아 조준하거나 다음 구역을 안다(Valve 가 서버 · 클라이언트의 퍼짐 씨앗을 가른 까닭).
     *          두 길로만 만든다.
     *          - `makeForWorld`: 서버 권위 게임. 넷 링크가 서버인 월드는 운영체제 난수, 혼자 하는 판과 클라이언트(예측한 모습)는 정해진 값이라 되풀이할 수 있다.
     *          - `makeFixed`: 같은 입력이면 같은 결과여야 하는 시뮬레이션(락스텝 · 롤백 · 테스트). 모든 참가자가 같은 씨앗을 나눈다 — 이런 게임은 씨앗을 숨길 수 없다.
     */
    class SW_GAME_API WorldSeed
    {
    public:
        /** @brief @p component 가 사는 월드의 씨앗입니다(서버면 운영체제 난수, 아니면 @p fixedSeed). */
        [[nodiscard]] static WorldSeed makeForWorld( const Component& component, uint32 fixedSeed );
        /** @brief 컴포넌트 없이 월드만 아는 쪽(게임 동작)의 `makeForWorld` 입니다. */
        [[nodiscard]] static WorldSeed makeForWorld( const GameObjectManager& manager, uint32 fixedSeed );
        /** @brief 정해진 씨앗입니다(결정적 시뮬레이션). */
        [[nodiscard]] static WorldSeed makeFixed( uint32 seed ) { return WorldSeed{ seed }; }

        uint32 getValue() const { return _value; }

    private:
        /** @brief 두 `makeForWorld` 의 몸통입니다. @p pLink 는 그 월드의 올라 있는 넷 링크이고 없으면 nullptr 입니다. */
        [[nodiscard]] static WorldSeed makeForLink( const SceneNetContext* pLink, uint32 fixedSeed );

        explicit WorldSeed( uint32 value )
            : _value{ value }
        {
        }

    private:
        uint32 _value;
    };

    /**
     * @class WorldSeedSink
     * @brief 서버 월드가 운영체제 난수로 뽑은 씨앗을 받는 자리입니다. `WorldSeed::makeForWorld` 가 게임 범위에서 찾아(`GameInstanceSubsystem::findSubsystem<WorldSeedSink>()`) 뽑을 때마다 부릅니다.
     * @details 받는 쪽(리플레이 기록 세션)은 위 층이라 바닥은 그 형식을 모른다. 받는 쪽이 이 칸을 멤버로 들고 게임 범위에 드러낸다(`SubsystemCollection::exposeMember`).
     *          언리얼 데모는 서버 난수가 복제 속성에 실려 따라온다. 여기는 의도를 다시 돌리는 재생이라 뽑은 값을 따로 받아 적는다.
     */
    class WorldSeedSink
    {
    public:
        using DrawnDelegate = Delegate<void( uint32 seed )>;

        explicit WorldSeedSink( DrawnDelegate onDrawn )
            : _onDrawn{ std::move( onDrawn ) }
        {
        }

        void notifyDrawn( uint32 seed ) const { _onDrawn( seed ); }

    private:
        DrawnDelegate _onDrawn;
    };
} // namespace sw
