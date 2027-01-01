/**
 * @file AdventureShadowWorld.h
 * @brief 액션 어드벤처의 빛 · 어둠 겹세계 규칙입니다 — 같은 땅의 두 겹을 틈과 거울로 오가고, 한쪽 겹에만 선 벽이 길을 바꿉니다.
 * @details 엔진 오브젝트를 모르는 보통 클래스다(`AdventureRelicState` 와 같다). 놓인 것(틈 · 벽 · 등불)은 씬 데이터(`AdventureShadowWorldRules`)가 정하고,
 *          판 상태(지금 겹 · 변한 모습 · 돌아갈 틈)는 반사 칸으로 저장한다. 체력 · 깃발처럼 판 밖의 것은 결과로 돌려주고 디렉터가 적용한다. 난수가 없다.
 *          빌린 것: 젤다 신들의 트라이포스 — 달의 진주(부적)가 없으면 어둠에서 힘없는 모습으로 변해 능력을 쓰지 못한다, 거울은 어둠 어디서나 쓰고 빛 세계의 그 자리에
 *          돌아갈 틈을 남긴다, 막힌 자리로는 넘어가지 못한다. 메트로이드 프라임 2 — 어둠의 공기는 등불 밖에서 체력을 깎는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 세계의 겹입니다. */
    ENUM()
    enum class AdventureWorldLayer : uint8
    {
        Light = 0,
        Shadow,
    };

    /** @brief 겹을 넘으려 한 결과입니다. */
    ENUM()
    enum class AdventureWorldShift : uint8
    {
        Entered = 0, ///< 빛 → 어둠
        Returned,    ///< 어둠 → 빛(그 자리에 돌아갈 틈이 남는다)
        NoPortal,    ///< 빛 세계인데 곁에 틈이 없다
        Blocked,     ///< 넘어갈 겹의 그 자리가 벽 안이다
    };

    /** @brief 한쪽 겹에만 선 벽 하나입니다(평면 사각). 다른 겹에서는 지나갑니다. */
    REFLECT()
    struct AdventureLayerWallDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        AdventureWorldLayer _layer{ AdventureWorldLayer::Light };
        PROPERTY( Required, Units = m )
        float2 _min{ 0.0f, 0.0f };
        PROPERTY( Required, Units = m )
        float2 _max{ 0.0f, 0.0f };
    };

    /** @brief 어둠 겹에 흩어진 조각 하나입니다. 걸어서 닿으면 모으고, 변한 모습이 감각을 켜면 냄새 자국이 보입니다(젤다 황혼의 공주). */
    REFLECT()
    struct AdventureShadowFragmentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Units = m )
        float2 _at{ 0.0f, 0.0f };
        PROPERTY( Tooltip = "Scent marks leading to the fragment, shown while the transformed player senses", Units = m )
        vector<float2> _listTrail{};
    };

    /** @brief 겹세계에 놓인 것과 수치입니다. 자리는 평면 (x, z) 입니다. */
    REFLECT()
    struct SW_KIT_API AdventureShadowWorldRules
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Portals of the light world that lead into the shadow world" )
        vector<float2> _listPortal{};
        PROPERTY( Tooltip = "The use command at a portal crosses the layers too (into the shadow world and back), without the mirror relic" )
        bool _bUseCrossesPortal{ false };
        PROPERTY( Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _fragmentRadius{ 0.8f };
        PROPERTY( Tooltip = "Fragments of the shadow world; collecting all of them sets Charm Flag" )
        vector<AdventureShadowFragmentDef> _listFragment{};
        PROPERTY( Tooltip = "Lamps of the shadow world; its air does not hurt within Lamp Radius of one" )
        vector<float2> _listLamp{};
        PROPERTY( Tooltip = "Walls that stand in one layer only" )
        vector<AdventureLayerWallDef> _listWall{};
        PROPERTY( Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _portalRadius{ 1.5f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _lampRadius{ 3.0f };
        PROPERTY( Min = 0, Tooltip = "Quarter hearts the shadow air takes every Drain Interval outside the lamps; 0 = harmless" )
        int32 _drainQuarters{ 1 };
        PROPERTY( Min = 0.1, Units = s )
        Duration _drainInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( FlagUse = "ReadSet", Tooltip = "Flag of the charm that keeps the true form in the shadow world; unset: nobody is transformed" )
        FlagName _charmFlag{};
        PROPERTY( FlagUse = "ReadSet", Tooltip = "Flag held while the player is in the shadow world (content swaps the look on it); unset: none" )
        FlagName _shadowFlag{};

        /** @brief 겹 @p layer 에만 선 벽 안이면 true 입니다. */
        bool isBlocked( AdventureWorldLayer layer, const float2& position ) const;
        /** @brief 겹 @p layer 에서 @p from → @p to 걸음이 벽에 막히면 true 입니다. 이미 벽 안이면 막지 않는다 — 벽 데이터가 바뀐 옛 세이브의 플레이어가 걸어 나온다. */
        bool isMoveBlocked( AdventureWorldLayer layer, const float2& from, const float2& to ) const { return isBlocked( layer, to ) && isBlocked( layer, from ) == false; }
        /** @brief 조각이 있는데 부적 깃발이 없거나 조각 id 가 겹치면(다 모을 수 없다) 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validate() const;
    };

    /**
     * @class AdventureShadowWorld
     * @brief 한 판의 겹세계 상태와 규칙입니다.
     */
    REFLECT()
    class SW_KIT_API AdventureShadowWorld
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 겹을 넘습니다. 빛 세계에서는 틈(씬의 틈이나 거울이 남긴 돌아갈 틈) 곁에서만 어둠으로 가고, 어둠에서는 어디서나 빛 세계의 그 자리로 돌아옵니다.
         * @param bHasCharm 부적을 지녔는지입니다. 없이 어둠에 들어가면 변한 모습이 됩니다.
         * @details 넘어갈 겹의 그 자리가 그 겹에만 선 벽 안이면 넘지 못합니다. 돌아오면 그 자리에 돌아갈 틈이 남고(하나뿐이다), 그 틈으로 들어가면 틈이 사라집니다.
         */
        AdventureWorldShift shift( const AdventureShadowWorldRules& rules, const float2& position, bool bHasCharm );
        /** @brief 걸음 하나입니다. 어둠의 공기가 이번 걸음에 깎는 체력(4분의 1 하트)을 돌려줍니다. 부적을 얻으면 변한 모습이 풀립니다. */
        [[nodiscard]] int32 update( const AdventureShadowWorldRules& rules, const float2& position, float32 deltaTime, bool bHasCharm );
        /** @brief 쓰러져 일어설 때 빛 세계로 돌아갑니다(돌아갈 틈은 남는다). */
        void returnToLight();
        /** @brief @p position 이 씬의 틈이나 돌아갈 틈 곁이면 true 입니다(겹은 보지 않는다). */
        bool isAtPortal( const AdventureShadowWorldRules& rules, const float2& position ) const;
        /** @brief 어둠 겹의 @p position 에서 닿는, 아직 모으지 않은 조각 하나를 모아 돌려줍니다. 빛 세계이거나 닿는 것이 없으면 nullptr 입니다. */
        [[nodiscard]] const AdventureShadowFragmentDef* collectFragment( const AdventureShadowWorldRules& rules, const float2& position );
        bool                                            hasFragment( const hashed_string& id ) const;
        /** @brief 조각이 있는 규칙에서 모두 모았으면 true 입니다. */
        bool  hasAllFragments( const AdventureShadowWorldRules& rules ) const;
        int32 getFragmentCount() const { return static_cast<int32>( _listCollectedFragment.size() ); }

        AdventureWorldLayer getLayer() const { return _layer; }
        bool                isShadow() const { return _layer == AdventureWorldLayer::Shadow; }
        /** @brief 부적 없이 어둠에 들어온 모습이면 true 입니다(거울 말고는 능력을 쓰지 못한다). */
        bool          isTransformed() const { return _bTransformed == SW_TRUE; }
        bool          hasReturnPortal() const { return _bHasReturnPortal == SW_TRUE; }
        const float2& getReturnPortal() const { return _returnPortal; }

    private:
        PROPERTY( RuntimeState )
        vector<hashed_string> _listCollectedFragment{}; ///< 모은 조각 id(`AdventureShadowFragmentDef::_id`)
        PROPERTY( RuntimeState )
        float2 _returnPortal{ 0.0f, 0.0f }; ///< 거울이 빛 세계에 남긴 틈
        PROPERTY( RuntimeState, Min = 0 )
        float32 _drainElapsed{ 0.0f }; ///< 등불 밖 어둠에 머문 시간(주기마다 깎고 줄인다)
        PROPERTY( RuntimeState )
        AdventureWorldLayer _layer{ AdventureWorldLayer::Light };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bTransformed{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHasReturnPortal{ SW_FALSE };
    };
} // namespace sw
