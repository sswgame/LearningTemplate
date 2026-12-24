/**
 * @file AdventureElementGrid.h
 * @brief 야생의 숨결의 화학 엔진입니다. 격자 셀(풀, 나무, 금속, 물, 얼음) 위에서 불, 전기, 얼음이 결정적으로 퍼지는 셀 자동자입니다.
 * @details 기반의 원소 규칙 테이블(`ElementRuleCatalog`)과 격자(`ElementGrid`) 위에 이 키트의 재질 열거형과 설정을 적용했다.
 *          규칙 테이블은 설정 값으로 만든다(기본표 `Content/common/data/elements/default.elements.xml` 을 바탕으로, 횃불은 뺐다).
 *          규칙은 한 스텝마다 스텝 시작 시점의 상태만 보고 정한 뒤 한꺼번에 바꾼다. 그래서 셀을 도는 순서가 결과를 바꾸지 않는다.
 *          - 불은 풀과 나무를 태운다. 탄 지 `_spreadDelaySteps` 스텝이 지나면 바람이 부는 쪽의 이웃(대각선 포함 한 칸)으로 옮겨 붙는다.
 *            바람이 없으면 네 이웃 모두에 붙는다. 바람을 거슬러서는 붙지 않는다(`_bCrosswindSpread` 가 true 면 바람의 옆 두 칸에도 붙는다).
 *          - 풀은 `_grassBurnSteps`, 나무는 `_woodBurnSteps` 스텝 동안 타고 사라진다(빈 칸이 된다). 타는 풀은 위로 오르는 기류를 만든다(활공에 쓴다).
 *          - 타는 칸의 네 이웃에 있는 얼음은 녹아서 물이 된다. 물, 금속, 얼음은 타지 않는다.
 *          - 전기는 닿은 칸에서 이어진(네 이웃) 금속과 물을 따라 한 번에 퍼지고 `_chargeSteps` 스텝 동안 남는다. 얼음은 전기를 막는다.
 *          - 얼음을 쓰면 물이 얼고, 타는 칸은 꺼진다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 셀의 재질입니다. */
    ENUM()
    enum class AdventureMaterial : uint8
    {
        Empty = 0, ///< 맨땅이거나 탄 자리
        Grass,
        Wood,
        Metal,
        Water,
        Ice
    };

    /** @brief `<Cell at material/>` 한 줄 — 풀밭 격자에서 풀이 아닌 칸(금속 · 물 띠)입니다. 자리는 격자 안이어야 한다. */
    REFLECT()
    struct AdventureCellDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Required )
        AdventureMaterial _material{ AdventureMaterial::Grass };
    };

    /**
     * @brief 화학 설정입니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `AdventureElementGrid::make` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API AdventureElementRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 0.001, Units = s )
        Duration _stepTime{ Duration::fromMilliseconds( 250 ) };
        PROPERTY( Min = 1, Max = 255 )
        int32 _grassBurnSteps{ 4 };
        PROPERTY( Min = 1, Max = 255 )
        int32 _woodBurnSteps{ 12 };
        PROPERTY( Min = 1, Max = 255 )
        int32 _spreadDelaySteps{ 1 }; ///< 불이 붙은 뒤 이 스텝부터 옆으로 옮겨 붙는다
        PROPERTY( Min = 1, Max = 255 )
        int32 _chargeSteps{ 2 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCrosswindSpread{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 화학 알림 종류입니다. 표(`ElementGrid`)의 알림 이름은 열거자 이름과 같다(`getEnumName` · `tryParseEnum`). */
    ENUM()
    enum class AdventureElementEventKind : uint8
    {
        Ignited = 0,
        BurnedOut, ///< 다 타서 빈 칸이 됐다
        Extinguished,
        Melted, ///< 얼음이 물이 됐다
        Frozen, ///< 물이 얼음이 됐다
        Electrified
    };

    /** @brief 화학 알림 하나입니다. */
    struct AdventureElementEvent
    {
        int2                      _cell{};
        AdventureElementEventKind _type{ AdventureElementEventKind::Ignited };
    };
} // namespace sw

namespace sw
{
    class Archive;

    /**
     * @class AdventureElementGrid
     * @brief 가로 × 세로 셀로 이루어진 격자입니다. 칸 좌표는 (x, y) 이고, 바람도 같은 축의 (−1..1, −1..1) 값입니다.
     */
    REFLECT( DevOnly )
    class SW_KIT_API AdventureElementGrid
    {
    public:
        REFLECT_BODY( DevOnly );

        /** @brief 격자는 규칙 테이블을 가리키므로, 복사하면 새 규칙 테이블을 가리키도록 다시 연결합니다. */
        AdventureElementGrid( const AdventureElementGrid& other );
        AdventureElementGrid& operator=( const AdventureElementGrid& other );

        /** @brief 격자 크기와 설정으로 처음 상태를 만듭니다. 크기가 1 보다 작거나 설정이 범위 밖이면 오류를 남기고 비어 있습니다(1 로 올려 받지 않는다). */
        [[nodiscard]] static optional<AdventureElementGrid> make( int32 width, int32 height, const AdventureElementRules& settings );

        void              setMaterial( const int2& cell, AdventureMaterial material );
        AdventureMaterial getMaterial( const int2& cell ) const;
        /** @brief 바람 방향입니다. 성분은 −1..1 로 자르며, (0, 0) 은 바람 없음입니다. */
        void setWind( const int2& wind );

        /** @brief 불을 붙입니다(불화살, 부싯돌). 풀과 나무는 붙고 얼음은 녹습니다. 무언가 바뀌었으면 true 를 반환합니다. */
        [[nodiscard]] bool applyFire( const int2& cell );
        /** @brief 냉기를 가합니다. 물은 얼고 타는 칸은 꺼집니다. 무언가 바뀌었으면 true 를 반환합니다. */
        [[nodiscard]] bool applyIce( const int2& cell );
        /** @brief 전기를 가합니다. 금속이나 물에 닿으면 이어진 금속과 물이 모두 대전되고, 대전된 칸 수를 반환합니다. */
        int32 applyElectric( const int2& cell );

        /** @brief 한 스텝 진행합니다. */
        void step();
        /** @brief 시간을 흘려 고정 스텝을 진행하고, 진행한 스텝 수를 반환합니다. */
        int32 update( GameSeconds frameTime );
        /** @brief 쌓인 알림을 @p outListEvent 뒤에 붙이고 비웁니다. */
        void pollEvents( vector<AdventureElementEvent>& outListEvent );

        bool isBurning( const int2& cell ) const;
        bool isCharged( const int2& cell ) const;
        /** @brief 위로 오르는 기류가 있는지(타는 풀이 있는지) 반환합니다. */
        bool hasUpdraft( const int2& cell ) const;
        /** @brief 기류가 있는 칸을 행 우선 순서로 반환합니다. */
        void  collectUpdraft( vector<int2>& outListCell ) const;
        int32 countBurning() const;
        /** @brief 모든 셀 상태의 해시입니다. 결정성 검증과 리플레이 비교에 씁니다. */
        uint64 computeStateHash() const;
        int32  getWidth() const { return _grid.getWidth(); }
        int32  getHeight() const { return _grid.getHeight(); }
        /** @brief 셀 · 상태가 바뀔 때마다(조작 · 스텝 · 읽기) 새로 받는 토큰입니다. 셀에서 만든 보기 목록을 든 쪽이 토큰을 들고 견주어 다시 만들지 정한다(복사본은 같은 셀이라 같은 토큰). */
        const IdentityToken& getRevision() const { return _revision; }

        /**
         * @brief 기반 격자의 칸, 바람, 고정 스텝, 스텝 수를 씁니다. 설정과 규칙 테이블은 `make` 에서 받은 것이라 싣지 않고, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 격자 크기가 다르거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 설정 값으로 만든 규칙 테이블과 그 안의 상태 · 플래그 · 자극 번호입니다. 격자(`ElementGrid`)가 이 표를 가리킵니다. */
        struct RuleSet
        {
            AdventureElementRules _settings{};
            ElementRuleCatalog    _table{};
            int32                 _burningStatus{ constant::invalid_index::kInt32 };
            int32                 _chargedStatus{ constant::invalid_index::kInt32 };
            int32                 _updraftFlag{ constant::invalid_index::kInt32 };
            int32                 _fireStimulus{ constant::invalid_index::kInt32 };
            int32                 _iceStimulus{ constant::invalid_index::kInt32 };
            int32                 _electricStimulus{ constant::invalid_index::kInt32 };

            /** @brief `_settings` 로 규칙 테이블을 채웁니다. 내용은 `default.elements.xml` 과 같고, 재질 번호는 `AdventureMaterial` 입니다. */
            void populate();
        };

        /** @brief `make` 가 검사한 규칙 표 @p rules 와 그 표로 만든 격자 @p grid 를 하나로 묶습니다. 격자는 이 객체의 표를 가리키도록 다시 연결합니다. */
        AdventureElementGrid( RuleSet&& rules, ElementGrid&& grid );

        /** @brief 자극을 가하고, 바뀐 셀이 있으면 토큰을 새로 받습니다. 바뀐 셀 수를 반환합니다. */
        int32 applyStimulus( const int2& cell, int32 stimulus );

    private:
        RuleSet _rules;
        PROPERTY( Transient )
        ElementGrid                               _grid;          ///< 바람 · 스텝 수는 테스트가 이 반사 칸으로 읽는다
        vector<ElementEvent>                      _listGridEvent; ///< 격자 알림을 옮겨 담는 버퍼(재사용한다)
        NotificationBuffer<AdventureElementEvent> _eventBuffer;
        IdentityToken                             _revision;
    };
} // namespace sw
