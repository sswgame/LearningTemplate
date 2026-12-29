/**
 * @file SignificanceComponent.h
 * @brief 중요도 단계에 따라 갱신 주기를 낮추겠다고 고른 오브젝트의 표시와 단계 표입니다(언리얼 Significance Manager 의 등록 대상 자리).
 * @details 이 컴포넌트가 없는 것은 늘 매 프레임 돈다. 단계는 `SignificanceSubsystem` 이 프레임마다 한 번 정하고, 소비하는 컴포넌트 · 애니메이션 LOD 가 읽는다.
 *          컴포넌트는 태그만 든다. 그 태그의 점수 함수와 단계 표는 게임 · 키트가 `SignificanceSubsystem::registerPolicy` 로 준다(정책이 없는 태그는 0 단계).
 *          단계는 게임 입력(`SignificanceSourceComponent` 의 자리, 점수 함수)만으로 정해 서버 · 클라이언트가 같다 — 화면 가시성은 보지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @struct SignificanceTier @brief 단계 하나입니다. 앞 단계일수록 중요합니다. */
    REFLECT()
    struct SW_API SignificanceTier
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m, Tooltip = "Objects whose score (effective distance) is this small use this tier" )
        float32 _maxDistance{ 0.0f };
        PROPERTY( Min = 1, Tooltip = "Frames between two updates of an object in this tier (1 = every frame)" )
        uint32 _framePeriod{ 1 };
        PROPERTY( Tooltip = "Most objects of one tag this tier holds; less significant ones drop to the next tier (0 = no limit)" )
        uint32 _maxCount{ 0 };
    };

    /** @struct SignificanceTierCatalog @brief 태그 하나의 단계 표입니다. 게임 · 키트의 데이터(씬 · 프리팹)라 `_base` 상속으로 물려주고 덮어씁니다. */
    REFLECT()
    struct SW_API SignificanceTierCatalog
    {
        REFLECT_BODY();

        PROPERTY()
        vector<SignificanceTier> _listTier; ///< 중요한 단계부터. 마지막 단계는 거리 · 수 제한 없이 나머지를 받는다
        PROPERTY( Min = 0.0, Units = m, Tooltip = "How far past a boundary a score must move before its tier changes" )
        float32 _hysteresis{ 2.0f };

        /** @brief 이력 구간 없이 본 @p distance 의 단계입니다. 표가 비면 0 입니다. */
        uint32 findTier( float32 distance ) const;
        /** @brief 지금 단계가 @p previousTier 일 때 @p distance 의 단계입니다. 경계를 `_hysteresis` 넘게 벗어날 때만 바뀝니다. */
        uint32 classify( float32 distance, uint32 previousTier ) const;
    };

    /**
     * @class SignificanceComponent
     * @brief 오브젝트의 중요도 단계를 듭니다. 낮은 단계에서는 `_framePeriod` 프레임에 한 번 차례가 오고, 건너뛴 시간은 차례에 모아 건넵니다.
     */
    REFLECT( Category = "Performance", DisplayName = "Significance", Tooltip = "Lowers this object's update rate when the game rates it insignificant" )
    class SW_API SignificanceComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SignificanceComponent );

        explicit SignificanceComponent( GameObject& owner );
        ~SignificanceComponent() override = default;

        const hashed_string& getTag() const { return _tag; }
        /** @brief 태그를 코드에서 정합니다. */
        void setTag( const hashed_string& tag ) { _tag = tag; }

        /** @brief 이번 프레임의 단계입니다(수 제한까지 반영). 0 이 가장 중요합니다. */
        FUNCTION( Watch = "Significance.Tier", Tooltip = "Significance tier of the object (0 = full rate)" )
        uint32 getTier() const { return _tier; }
        /** @brief 표의 마지막 단계(둘 이상일 때)면 true 입니다 — 소비자가 간이 처리로 내려갑니다. */
        bool isSimplified() const { return _bSimplified == SW_TRUE; }
        /** @brief 이번 프레임이 차례면 지난 차례 뒤로 모인 시간, 아니면 0 입니다. */
        Duration getScheduledDuration() const { return _turnDuration; }
        /** @brief @p object 의 갱신 주기입니다. 컴포넌트가 없으면 1 입니다. */
        static uint32 findFramePeriod( const GameObject& object );
        /** @brief @p object 가 간이 단계(`isSimplified`)면 true 입니다. 컴포넌트가 없거나 꺼져 있으면 false 입니다 — 고르지 않은 오브젝트는 늘 온전히 돈다. */
        static bool isSimplifiedObject( const GameObject& object );

        /**
         * @brief 점수(유효 거리) @p score 를 받아 표의 단계를 돌려줍니다. `SignificanceSubsystem` 이 부릅니다.
         * @details 처음이거나 점수가 이력 구간보다 크게 한 번에 뛰면(순간 이동 · 상호작용) 이력 구간 없이 바로 그 단계입니다.
         */
        uint32 updateScoreTier( float32 score, const SignificanceTierCatalog& table );
        /** @brief 지금 단계를 점수가 고른 대로 갖고 있으면(수 제한에 밀리지 않았으면) true 입니다 — 수 제한의 자리를 지키는 우선권입니다. */
        bool hasScoreTier() const { return _bScored == SW_TRUE && _tier == _scoreTier; }
        /** @brief 점수를 낼 입력이 없는 프레임입니다. 다음 점수는 이력 구간 없이 받습니다. */
        void clearScore() { _bScored = SW_FALSE; }
        /**
         * @brief 이번 프레임의 단계 · 주기 · 흐른 시간을 적용합니다. 차례는 프레임 번호 @p frameIndex 로 정하고, 단계가 올라간 프레임은 바로 차례입니다.
         */
        void advance( uint32 tier, uint32 framePeriod, bool bSimplified, Duration delta, uint64 frameIndex );

    private:
        friend struct SignificanceComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이번 단계의 갱신 주기(프레임)입니다. */
        uint32 getFramePeriod() const { return _framePeriod; }

    private:
        PROPERTY( Category = "Significance", Tooltip = "Objects sharing a tag share the game's score function, tier table and per-tier limits" )
        hashed_string _tag{};

        PROPERTY( RuntimeState )
        uint32 _scoreTier{ 0 };
        PROPERTY( RuntimeState )
        uint32 _tier{ 0 };
        PROPERTY( RuntimeState, Units = m )
        float32 _lastScore{ 0.0f };
        PROPERTY( RuntimeState, Units = ms )
        Duration _waitDuration{};
        PROPERTY( NoSave, Units = ms )
        Duration _turnDuration{};
        // 주기 · 간이 단계는 시간이 흐른 프레임에만 다시 적힌다(`advance`). 멈춘 프레임에 되돌린 쪽도 읽으므로(애니메이션 주기 · 래그돌 히트 존) 싣는다.
        PROPERTY( RuntimeState )
        uint32 _framePeriod{ 1 };
        PROPERTY( RuntimeState )
        uint8 _bScored : 1;
        PROPERTY( RuntimeState )
        uint8 _bSimplified : 1;
    };
} // namespace sw
