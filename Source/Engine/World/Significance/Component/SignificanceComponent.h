/**
 * @file SignificanceComponent.h
 * @brief 중요도(거리 단계)에 따라 갱신 주기를 낮추겠다고 고른 오브젝트의 표시와 단계 표입니다(언리얼 Significance Manager 의 등록 대상 자리).
 * @details 이 컴포넌트가 없는 것은 늘 매 프레임 돈다. 단계는 `SignificanceSubsystem` 이 프레임마다 한 번 정하고, 소비하는 컴포넌트가 읽는다.
 *          단계는 게임 입력(`SignificanceSourceComponent` 의 자리)만으로 정해 서버 · 클라이언트가 같다 — 화면 가시성은 보지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SignificanceTier @brief 단계 하나입니다. 앞 단계일수록 중요합니다. */
    REFLECT()
    struct SW_API SignificanceTier
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m, Tooltip = "Objects this close to a significance source use this tier" )
        float32 _maxDistance{ 0.0f };
        PROPERTY( Min = 1, Tooltip = "Frames between two updates of an object in this tier (1 = every frame)" )
        uint32 _framePeriod{ 1 };
        PROPERTY( Tooltip = "Most objects of one tag this tier holds; farther ones drop to the next tier (0 = no limit)" )
        uint32 _maxCount{ 0 };
    };

    /** @struct SignificanceTable @brief 단계 표입니다. 프리팹 `_base` 상속으로 물려주고 덮어씁니다. */
    REFLECT()
    struct SW_API SignificanceTable
    {
        REFLECT_BODY();

        PROPERTY()
        vector<SignificanceTier> _listTier; ///< 가까운 단계부터. 마지막 단계는 거리 · 수 제한 없이 나머지를 받는다
        PROPERTY( Min = 0.0, Units = m, Tooltip = "How far past a boundary an object must move before its tier changes" )
        float32 _hysteresis{ 2.0f };

        /** @brief 히스테리시스 없이 본 @p distance 의 단계입니다. 표가 비면 0 입니다. */
        uint32 findTier( float32 distance ) const;
        /** @brief 지금 단계가 @p previousTier 일 때 @p distance 의 단계입니다. 경계를 `_hysteresis` 넘게 벗어날 때만 바뀝니다. */
        uint32 classify( float32 distance, uint32 previousTier ) const;
    };

    /**
     * @class SignificanceComponent
     * @brief 오브젝트의 중요도 단계를 듭니다. 낮은 단계에서는 `_framePeriod` 프레임에 한 번 차례가 오고, 건너뛴 시간은 차례에 모아 건넵니다.
     */
    REFLECT( Category = "Performance", DisplayName = "Significance", Tooltip = "Lowers this object's update rate when it is far from every significance source" )
    class SW_API SignificanceComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SignificanceComponent );

        explicit SignificanceComponent( GameObject& owner );
        ~SignificanceComponent() override = default;

        const hashed_string&     getTag() const { return _tag; }
        const SignificanceTable& getTable() const { return _table; }
        /** @brief 단계 표와 태그를 코드에서 정합니다. */
        void setTable( const hashed_string& tag, const SignificanceTable& table );

        /** @brief 이번 프레임의 단계입니다(수 제한까지 반영). 0 이 가장 중요합니다. */
        FUNCTION( Watch = "Significance.Tier", Tooltip = "Significance tier of the object (0 = full rate)" )
        uint32 getTier() const { return _tier; }
        /** @brief 표의 마지막 단계(둘 이상일 때)면 true 입니다 — 소비자가 간이 처리로 내려갑니다. */
        bool isSimplified() const { return _table._listTier.size() > 1 && _tier + 1 >= _table._listTier.size(); }
        /** @brief 이번 프레임이 차례면 지난 차례 뒤로 모인 시간, 아니면 0 입니다. */
        Duration getTurnDuration() const { return _turnDuration; }

        /** @brief 거리로 정한 단계를 갱신해 돌려줍니다(히스테리시스). `SignificanceSubsystem` 이 부릅니다. */
        uint32 updateDistanceTier( float32 distance );
        /** @brief 이번 프레임의 단계 @p tier 와 흐른 시간을 적용합니다. 단계가 올라가면 그 프레임이 바로 차례입니다. */
        void advance( uint32 tier, Duration delta );

    private:
        PROPERTY( Category = "Significance", Tooltip = "Objects sharing a tag share the per-tier object limits" )
        hashed_string _tag{};
        PROPERTY( Category = "Significance", DisplayName = "Tiers" )
        SignificanceTable _table{};

        PROPERTY( RuntimeState )
        uint32 _distanceTier{ 0 };
        PROPERTY( RuntimeState )
        uint32 _tier{ 0 };
        PROPERTY( RuntimeState )
        uint32 _waitFrameCount{ 0 };
        PROPERTY( RuntimeState, Units = ms )
        Duration _waitDuration{};
        PROPERTY( Transient, Units = ms )
        Duration _turnDuration{};
    };
} // namespace sw
