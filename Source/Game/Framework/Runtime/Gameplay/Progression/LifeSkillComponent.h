/**
 * @file LifeSkillComponent.h
 * @brief 플레이어 한 명의 생활 레벨(채집 · 낚시 · 가공 · 요리 · 연금 · 사냥 · 조련 · 무역)과 생산 기운입니다(검은사막 생활 · 행동력 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ExperienceCurve;

    /** @brief 생활 종류입니다. 낮은 번호부터 `LifeSkillComponent` 의 경험치 칸 순서다. */
    ENUM()
    enum class LifeSkillKind : uint8
    {
        Gathering = 0,
        Fishing,
        Processing,
        Cooking,
        Alchemy,
        Hunting,
        Taming,
        Trading, ///< 마지막 — 개수를 여기서 센다
    };

    /**
     * @class LifeSkillComponent
     * @brief 생활 경험치(종류마다 누적)와 생산 기운입니다. 농장 생활 · 거점 경영이 행동마다 올리고 기운을 씁니다.
     * @details 레벨은 누적 경험치를 곡선(`_curve`)으로 읽은 값이라 저장하지 않습니다. 기운은 쓴 양만 저장해 새 판은 가득 찬 채로 시작합니다.
     *          농장의 기력(몸을 쓰는 도구 비용)과 다른 값입니다. 찾기 · 세이브는 `WalletComponent` 와 같습니다.
     */
    REFLECT( Category = "Framework", DisplayName = "Life Skills", Tooltip = "One player's life-skill levels and production energy, on the controller object" )
    class SW_GAME_API LifeSkillComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LifeSkillComponent );

        /** @brief 생활 상태를 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool   kStateBytesRoot = true;
        static constexpr uint32 kSkillCount     = static_cast<uint32>( LifeSkillKind::Trading ) + 1;

        explicit LifeSkillComponent( GameObject& owner );
        ~LifeSkillComponent() override;

        SW_DECLARE_STATE_IO_OR_REVERT();
        SW_DEFERRED_STATE_RESTORE( _restore );

        bool isOpen() const { return _restore.isOpen(); }

        /** @brief @p kind 의 경험치를 더하고 오른 레벨 수를 돌려줍니다. 0 이하는 무시합니다. */
        int32 gain( LifeSkillKind kind, int64 xp );
        int64 getTotalXP( LifeSkillKind kind ) const;
        int32 getLevel( LifeSkillKind kind ) const;
        /** @brief @p kind 의 레벨이 채집 · 낚시 · 가공 · 요리 · 조련 · 작업 산출에 더 얹는 개수입니다(`_levelsPerBonus` 레벨마다 하나). 무역은 이 값만큼 단가를 올립니다. */
        int32 getYieldBonus( LifeSkillKind kind ) const;
        /** @brief 기운 @p cost 를 씁니다. 모자라면 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] bool trySpendEnergy( int32 cost );
        /** @brief 게임 시간 @p hours 만큼 기운이 찹니다. */
        void recoverEnergy( int32 hours );
        FUNCTION( Watch = "Life.Energy", Tooltip = "Production energy left (LifeSkillComponent)" )
        int32 getEnergy() const;
        /** @brief 감시 값용 레벨입니다. @p skill 은 `LifeSkillKind` 이름이고 모르는 이름이면 값이 없습니다. */
        FUNCTION( Watch = "Life.Level", Tooltip = "Life-skill level of the skill named key" )
        optional<int32> findLevel( const hashed_string& skill ) const;

    private:
        /** @brief 곡선 값이 선언 범위 밖이면 false 입니다(`setFormula` 가 오류를 남긴다). */
        [[nodiscard]] bool rebuildCurve( ExperienceCurve& outCurve ) const;

    private:
        PROPERTY( RuntimeState )
        vector<int64> _listXP{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _spentEnergy{ 0 };
        PROPERTY( CustomState )
        DeferredStateRestore _restore;
        PROPERTY( Min = 1, Tooltip = "Maximum production energy" )
        int32 _maxEnergy{ 100 };
        PROPERTY( Min = 0, Tooltip = "Energy recovered per game hour" )
        int32 _energyPerHour{ 5 };
        PROPERTY( Min = 1, Tooltip = "Highest life-skill level" )
        int32 _maxLevel{ 50 };
        PROPERTY( Min = 1, Tooltip = "Life-skill levels per one extra item produced" )
        int32 _levelsPerBonus{ 10 };
        PROPERTY( Min = 1.0, Tooltip = "Experience needed from level 1 to 2; level L needs base * L^exponent" )
        float32 _baseXP{ 30.0f };
        PROPERTY( Min = 0.0, Tooltip = "Growth exponent of the experience curve" )
        float32 _exponentXP{ 1.5f };
    };
} // namespace sw
