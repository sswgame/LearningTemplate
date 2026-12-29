/**
 * @file AdventureElementGrid.h
 * @brief 야생의 숨결의 화학 엔진입니다. 격자 셀(풀, 나무, 금속, 물, 얼음) 위에서 불, 전기, 얼음이 결정적으로 퍼지는 셀 자동자입니다.
 * @details 기반의 원소 규칙 테이블(`ElementRuleCatalog`, `*.elements.xml`)과 격자(`ElementGrid`) 위에 이 키트의 재질 열거형을 적용했다. 타는 스텝 수 · 번지는 지연 · 옆바람 · 대전 시간은 모두 표에 있다.
 *          표는 이 키트가 부르는 이름을 모두 선언해야 한다: 재질은 `AdventureMaterial` 의 열거자 이름, 상태 `Burning` · `Charged`, 플래그 `Updraft`, 자극 `Fire` · `Ice` · `Electric`.
 *          하나라도 없으면 격자를 만들지 않는다. 알림은 표의 이름이 `AdventureElementEventType` 의 열거자 이름인 것만 옮긴다.
 *          규칙은 한 스텝마다 스텝 시작 시점의 상태만 보고 정한 뒤 한꺼번에 바꾼다. 그래서 셀을 도는 순서가 결과를 바꾸지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 셀의 재질입니다. 열거자 이름이 규칙 테이블의 `<Material id>` 입니다. */
    ENUM()
    enum class AdventureMaterial : uint8
    {
        Empty = 0, ///< 맨땅이거나 탄 자리
        Grass,
        Wood,
        Metal,
        Water,
        Ice,
        Count,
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

    /** @brief 화학 알림 종류입니다. 표(`ElementGrid`)의 알림 이름은 열거자 이름과 같다(`EnumNameCache::getEnumName` · `EnumNameCache::tryParseEnum`). */
    ENUM()
    enum class AdventureElementEventType : uint8
    {
        Ignited = 0,
        BurnedOut, ///< 다 타서 빈 칸이 됐다
        Extinguished,
        Melted, ///< 얼음이 물이 됐다
        Frozen, ///< 물이 얼음이 됐다
        Electrified,
    };

    /** @brief 화학 알림 하나입니다. */
    struct AdventureElementEvent
    {
        int2                      _cell{};
        AdventureElementEventType _type{ AdventureElementEventType::Ignited };
    };

    class Archive;

    /**
     * @class AdventureElementGrid
     * @brief 가로 × 세로 셀로 이루어진 격자입니다. 칸 좌표는 (x, y) 이고, 바람도 같은 축의 (−1..1, −1..1) 값입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API AdventureElementGrid
    {
    public:
        REFLECT_BODY( DevReflect );

        /**
         * @brief 격자 크기와 규칙 테이블로 처음 상태를 만듭니다. 격자(복사본 포함)는 표를 함께 쥡니다.
         * @return 크기가 1 보다 작거나, 표가 이 키트의 이름을 다 선언하지 않았거나, 규칙이 이 키트가 모르는 재질로 바꾸면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] static optional<AdventureElementGrid> make( int32 width, int32 height, shared_ptr<const ElementRuleCatalog> pTable );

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
         * @brief 기반 격자의 칸, 바람, 고정 스텝, 스텝 수를 씁니다. 규칙 테이블은 `make` 에서 받은 것이라 싣지 않고, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 격자 크기가 다르거나 이 키트가 모르는 재질이 있거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 이 키트가 부르는 이름을 규칙 테이블에서 찾은 번호입니다. */
        struct RuleIndices
        {
            EnumArray<AdventureMaterial, int32> _arrMaterial{};
            int32                               _burningStatus{ constant::invalid_index::kInt32 };
            int32                               _chargedStatus{ constant::invalid_index::kInt32 };
            int32                               _updraftFlag{ constant::invalid_index::kInt32 };
            int32                               _fireStimulus{ constant::invalid_index::kInt32 };
            int32                               _iceStimulus{ constant::invalid_index::kInt32 };
            int32                               _electricStimulus{ constant::invalid_index::kInt32 };

            /** @brief 표의 재질 번호 @p material 이 뜻하는 이 키트의 재질입니다. 표에만 있는 재질(`Torch` 등)이면 비어 있습니다. */
            optional<AdventureMaterial> findMaterial( int32 material ) const;
        };

        /** @brief `make` 가 검사한 표 @p pTable · 번호 @p indices 와 그 표로 만든 격자 @p grid 를 하나로 묶습니다. */
        AdventureElementGrid( shared_ptr<const ElementRuleCatalog> pTable, const RuleIndices& indices, ElementGrid&& grid );

        /** @brief @p table 에서 이 키트가 부르는 이름을 모두 찾습니다. 하나라도 없으면 없는 이름마다 오류를 남기고 비어 있습니다. */
        static optional<RuleIndices> findRuleIndices( const ElementRuleCatalog& table );
        /** @brief 표의 규칙이 바꾸는 재질이 모두 `AdventureMaterial` 이면 true 입니다. 아니면 `getMaterial` 이 말할 수 없는 칸이 생깁니다. */
        static bool hasOnlyKnownMaterials( const ElementRuleCatalog& table, const RuleIndices& indices );

        /** @brief 자극을 가하고, 바뀐 셀이 있으면 토큰을 새로 받습니다. 바뀐 셀 수를 반환합니다. */
        int32 applyStimulus( const int2& cell, int32 stimulus );

    private:
        shared_ptr<const ElementRuleCatalog> _pTable; ///< `_grid` 가 가리키는 공유 표(쥔 동안 산다)
        RuleIndices                          _indices;
        PROPERTY( NoSave )
        ElementGrid                               _grid;          ///< 바람 · 스텝 수는 테스트가 이 반사 칸으로 읽는다
        vector<ElementEvent>                      _listGridEvent; ///< 격자 알림을 옮겨 담는 버퍼(재사용한다)
        NotificationBuffer<AdventureElementEvent> _eventBuffer;
        IdentityToken                             _revision;
    };
} // namespace sw
