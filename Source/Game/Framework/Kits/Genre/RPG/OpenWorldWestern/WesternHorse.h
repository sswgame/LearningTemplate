/**
 * @file WesternHorse.h
 * @brief 말 한 마리를 다룹니다. 유대 단계(타기, 손질, 먹이, 달래기 경험치), 단계별 능력 해금, 체력, 스태미나 게이지(기반 `RegenGauge`)와 코어, 질주, 겁먹음을 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/BondRules.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WesternHorseDef;

    class Archive;
    class ItemCatalog;
    class WesternCatalog;

    /** @brief 겁을 먹었을 때의 반응입니다. */
    ENUM()
    enum class WesternHorseReaction : uint8
    {
        Calm = 0, ///< 버텼다
        Rearing,  ///< 뒷발로 섰다(잠깐 움직일 수 없다)
        Bucked,   ///< 탄 사람을 떨어뜨렸다
    };

    /**
     * @class WesternHorse
     * @brief 코어는 0..100 입니다. 게이지 회복 속도는 코어에 비례합니다(코어가 0이면 생존 설정의 `_minRegenScale` 배). 코어는 게임 시간으로 줄고
     *        먹이로 찹니다. 겁은 쌓였다가 식고, 임계값(1)을 넘으면 시드 난수로 뒷발 서기와 낙마를 정합니다. 용기와 유대가 높을수록 덜 쌓이고 덜 떨어뜨립니다.
     */
    REFLECT( Abstract )
    class SW_KIT_API WesternHorse
    {
    public:
        /** @brief 말에 생긴 일입니다. */
        struct Event
        {
            ENUM()
            enum class Type : uint8
            {
                BondLevelUp = 0, ///< _value 는 새 단계
                AbilityUnlocked, ///< _ability 가 열렸다
                Exhausted,       ///< 질주하다 스태미나가 바닥났다
                Spooked,         ///< 뒷발로 섰다
                ThrewRider,      ///< 탄 사람을 떨어뜨렸다
            };
            hashed_string _ability{};
            int32         _value{ 0 };
            Type          _type{ Type::BondLevelUp };
        };

        REFLECT_BODY();

        static constexpr float32 kCoreMax       = 100.0f; ///< 플레이어 코어 상한과 같다(`WesternHorse.cpp` 의 static_assert)
        static constexpr float32 kFearThreshold = 1.0f;

        /** @brief 품종으로 만듭니다. 품종이 없거나 게이지 설정이 거절되면 빈 값을 반환합니다. @p items 는 먹이(`WesternFoodFragment`)를 찾는 공통 아이템 카탈로그이고, 빌리므로 말보다 오래 살아야 합니다. */
        [[nodiscard]] static optional<WesternHorse> make( const WesternCatalog& catalog, const ItemCatalog& items, const hashed_string& horseID, uint32 seed );
        /**
         * @brief 시간을 흘립니다. 게이지 회복(코어 배율), 코어 감소, 겁 식기, 탄 시간 경험치를 처리합니다.
         * @param deltaTime 실제 초 @param gameHours 이번에 흐른 게임 시간
         */
        void update( GameSeconds frameTime, float32 gameHours );
        void setRidden( bool bRidden ) { _bRidden = bRidden ? SW_TRUE : SW_FALSE; }
        /** @brief 이번 프레임에 질주합니다. 스태미나가 바닥나면 false 를 반환하며, 질주를 멈춰야 합니다. */
        bool gallop( float32 deltaTime );
        /** @brief 겁을 줍니다(총소리, 뱀, 곰). @p amount 가 1이면 용기 없는 말이 바로 한계를 넘습니다. */
        WesternHorseReaction frighten( float32 amount );
        /**
         * @brief @p partner 와 교배해 이 말이 새끼가 됩니다. 두 말 모두 유대 단계와 남은 교배 횟수가 있어야 하며, 아니면 false 이고 그대로입니다.
         * @details 새끼는 이 품종이고 유대 0 · 교배 0 회로 시작한다. 세대는 부모의 낮은 세대이고 `upChance` 로 하나 오른다. 상대의 교배 횟수가 하나 는다.
         */
        [[nodiscard]] bool breed( WesternHorse& partner );
        int32              getGeneration() const { return _generation; }
        int32              getBreedCount() const { return _breedCount; }
        /**
         * @brief 곁에서 하는 돌봄 활동 id 입니다. 어느 것을 어떤 차례로 할지는 말 오브젝트의 `RaisingComponent` 활동 목록이 정하고, 말은 지금 되는지와 효과만 압니다.
         */
        static constexpr const utf8* kCalmActivity  = "calm";
        static constexpr const utf8* kBrushActivity = "brush";
        static constexpr const utf8* kFeedActivity  = "feed";
        /** @brief 말이 아는 돌봄 활동 모두입니다. 말 오브젝트의 활동 목록은 이 안에서만 적는다(`isCareActivity`). */
        static constexpr const utf8* kArrCareActivity[] = { kCalmActivity, kBrushActivity, kFeedActivity };
        /** @brief @p activityID 가 말이 아는 돌봄이면 true 입니다. */
        [[nodiscard]] static bool isCareActivity( const hashed_string& activityID );
        /**
         * @brief @p activityID 돌봄이 지금 할 일이 있으면 true 입니다. 달래기는 겁먹었을 때, 솔질은 타지 않았고 손질 대기가 지났을 때, 먹이는 @p foodID 한 몫이 낭비 없이 들어갈 만큼 코어 · 게이지가
         *        비었을 때입니다(계속 눌러 유대 경험치를 모을 수 없다). 모르는 활동은 false 입니다.
         */
        [[nodiscard]] bool canCare( const hashed_string& activityID, const hashed_string& foodID ) const;
        /** @brief `canCare` 가 참이면 그 돌봄을 하고 true 입니다. */
        [[nodiscard]] bool applyCare( const hashed_string& activityID, const hashed_string& foodID );
        void               addBondXP( float32 amount );
        /**
         * @brief 총상을 입습니다(쏘는 추적의 총알). 탄 사람이 있는데 체력 게이지가 바닥나면 말이 쓰러지며 그 사람을 떨어뜨리고(`Bucked`, 이벤트 `ThrewRider`) 아니면 `Calm` 입니다.
         * @details 겁(`frighten`)과 달리 난수를 쓰지 않는다 — 총에 맞은 말은 확률이 아니라 체력으로 쓰러진다.
         */
        WesternHorseReaction takeDamage( float32 amount );

        /** @brief 모은 유대 경험치를 반환합니다(정수 경험치에 아직 1이 안 된 소수를 더한 값). */
        float32           getBondExperience() const { return static_cast<float32>( _bond._value ) + _bondXPCarry; }
        bool              hasAbility( const hashed_string& abilityID ) const;
        float32           getFear() const { return _fear; }
        const RegenGauge& getStamina() const { return _stamina; }
        void              pollEvents( vector<Event>& outListEvent );
        /**
         * @brief 품종 id, 열린 능력, 체력, 스태미나 게이지, 난수, 코어, 유대(레벨 진행과 소수), 겁, 손질한 뒤 시간, 탔는지, 질주를 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 품종이 카탈로그에 없거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다(품종이 다르면 그 품종의 게이지 설정으로 바꿉니다).
         */
        SW_DECLARE_STATE_IO();

    private:
        WesternHorse( const WesternCatalog& catalog, const ItemCatalog& items, const WesternHorseDef& def, NeedCatalog coreNeeds, const RegenGauge& health, const RegenGauge& stamina, uint32 seed );

        void    applyBondLevel( int32 level );
        float32 computeFearResist() const;
        /** @brief 마지막 단계의 누적 경험치입니다(유대 값의 상한). */
        int32 computeMaxBondXP() const;
        /** @brief @p foodID 한 몫이 낭비 없이 들어갈 만큼 코어나 게이지가 비었으면 true 입니다(먹이의 코어 · 게이지 값이 0 인 칸은 보지 않는다). 모르는 먹이면 false 입니다. */
        [[nodiscard]] bool canUseFood( const hashed_string& foodID ) const;
        /** @brief 읽은 능력이 겹치지 않고 모두 지금 유대 단계까지 열린 것인지 반환합니다. 능력 목록은 `applyBondLevel` 만 채웁니다. */
        [[nodiscard]] bool hasUnlockedAbilities() const;
        /** @brief 솔질합니다. 손질 대기 시간이 지났으면 경험치가 붙고 true 를 반환합니다. */
        FUNCTION( TestCallable )
        bool brush();
        /** @brief 먹이를 줍니다. 코어와 게이지를 회복하고 유대 경험치를 줍니다. 모르는 먹이면 false 를 반환합니다. */
        FUNCTION( TestCallable )
        bool feed( const hashed_string& foodID );
        /** @brief 달랩니다. 겁을 지우고 유대 경험치를 조금 줍니다. 겁이 없으면 달랠 것이 없어 경험치 없이 false 를 반환합니다. */
        FUNCTION( TestCallable )
        bool calm();
        /** @brief 지금 유대 단계를 반환합니다(카탈로그의 `level`). */
        FUNCTION( TestCallable )
        int32 getBondLevel() const;
        /** @brief 체력 · 스태미나 코어(0..`kCoreMax`)입니다. 게이지 회복 배율을 정하고 게임 시간으로 줍니다. */
        FUNCTION( TestCallable )
        float32 getHealthCore() const;
        FUNCTION( TestCallable )
        float32 getStaminaCore() const;

    private:
        PROPERTY( NoSave )
        NotificationBuffer<Event> _eventBuffer;
        PROPERTY( RuntimeState )
        vector<hashed_string> _listAbility{}; ///< 지금 단계까지 열린 능력
        const WesternCatalog* _pCatalog;
        const ItemCatalog*    _pItemCatalog; ///< 먹이 조각
        PROPERTY( NoSave )
        const WesternHorseDef* _pDef; ///< 개발 구성의 칸은 테스트가 읽는다
        PROPERTY( NoSave )
        NeedCatalog _coreNeeds; ///< 코어 둘의 수치 표(품종의 감소 속도로 만든다)
        PROPERTY( RuntimeState )
        NeedSet _needs{}; ///< 코어 값
        PROPERTY( RuntimeState )
        BondValue _bond{}; ///< 값은 누적 유대 경험치다. 레벨은 `WesternCatalog::getBondCurve` 의 역이고 레벨 L 은 카탈로그 단계의 L − 1 번째다
        PROPERTY( RuntimeState, Min = 0 )
        float32 _bondXPCarry{ 0.0f }; ///< 아직 1이 안 된 유대 경험치(타기는 초당 소수로 쌓인다)
        PROPERTY( RuntimeState, Min = 0 )
        float32 _fear{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _hoursSinceBrush{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRidden{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bGalloping{ SW_FALSE }; ///< 이번 `update` 앞에 질주했다(코어가 더 줄어든다)
        PROPERTY( RuntimeState, Min = 1 )
        int32 _generation{ 1 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _breedCount{ 0 };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        RegenGauge _health{};
        PROPERTY( RuntimeState )
        RegenGauge _stamina{};
    };
} // namespace sw
