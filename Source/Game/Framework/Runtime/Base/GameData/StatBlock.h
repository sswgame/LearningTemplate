/**
 * @file StatBlock.h
 * @brief 이름마다 수치를 두는 집합입니다. 장비 능력치, 스킬 보너스, 보상, 비용처럼 "종류를 코드가 정하지 않는" 숫자 목록에 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/NamedText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;
    class XMLNode;

    /** @brief 이름 붙은 수치 하나입니다. */
    REFLECT()
    struct StatValue
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required )
        float32 _value{ 0.0f };
    };

    /**
     * @class StatBlock
     * @brief 넣은 순서를 지키는 작은 이름 → 값 목록입니다(보통 열 개 안팎이라 선형 조회가 맵보다 빠르다).
     * @details XML 은 `<Stats armor="5" speed="-0.1"/>` 처럼 속성 이름이 곧 능력치 이름입니다. 능력치 종류를 데이터가 정해 칸으로 선언할 수 없으므로 값 목록이 모든 속성을 받는다(`ExtraAttributeList`).
     *          다른 형식의 `PROPERTY( Name = "Cost" )` 칸이면 자식 원소 `<Cost gold="5" wood="2"/>` 다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API StatBlock
    {
    public:
        REFLECT_BODY();

        void setValue( const hashed_string& name, float32 value );
        void addValue( const hashed_string& name, float32 value );
        /** @brief 더하는 값(보너스 · 비용 · 자원)으로 읽습니다. 없는 이름의 기여는 합의 항등원 0 입니다 — 호출부가 다른 기본값을 넣지 않는다. */
        float32 getValue( const hashed_string& name ) const;
        /** @brief 이름이 있을 때만 값입니다. 반드시 있어야 하는 값(지속 시간 · 배율)은 이것으로 읽고 없음을 오류로 다룹니다. */
        [[nodiscard]] optional<float32> findValue( const hashed_string& name ) const;
        /** @brief 곱하는 배율로 읽습니다. 없는 이름은 곱의 항등원 1 입니다(보정이 없음) — 호출부가 다른 기본값을 넣지 않는다. */
        float32 getScale( const hashed_string& name ) const;
        bool    hasValue( const hashed_string& name ) const;
        /** @brief @p other 의 값을 더합니다(@p scale 배). */
        void merge( const StatBlock& other, float32 scale = 1.0f );
        void clear() { _listValue.clear(); }
        /** @brief 여러 자원 비용 @p cost 의 모든 이름에서 이 블록의 값이 모자라지 않은지입니다. RTS, 도시 건설, 정복 장르의 여러 자원 지갑에 씁니다. */
        bool canAfford( const StatBlock& cost ) const;
        /** @brief @p cost 를 모두 낼 수 있으면 빼고 true, 하나라도 모자라면 아무것도 빼지 않고 false 입니다. */
        [[nodiscard]] bool trySpend( const StatBlock& cost );

        /**
         * @brief 노드의 속성을 능력치로 읽어 더합니다. 모두 유한한 숫자여야 합니다.
         * @details 숫자가 아니거나 NaN · 무한이면 @p context 에 오류(`XMLFields.ValueUnreadable`)를 적고 그 속성은 더하지 않는다. 하나라도 틀리면 false 다.
         *          `gold="1O"` 같은 오타를 건너뛰면 그 비용 · 보상이 말없이 0 이 된다(유니티 `ScriptableObject` 검증 · 언리얼 `UDataTable` 가져오기처럼 틀린 칸은 오류다).
         */
        [[nodiscard]] bool readAttributes( const XMLNode& node, ValidationContext& context );
        /**
         * @brief 이름이 모두 읽는 쪽이 아는 @p listName 안인지 봅니다. 모르는 이름마다 @p context 에 오류(`StatBlock.UnknownName`)를 적고 false 입니다. @p pOwnerName 은 이 블록을 적은 줄의 id 입니다.
         * @details 없는 이름은 0 이나 1 로 읽히므로 `might` 를 `migth` 로 적은 데이터는 말없이 아무 일도 하지 않는다. 한 읽는 쪽만 쓰는 표는 읽거나 시작할 때 이것으로 본다.
         */
        [[nodiscard]] bool validateNames( vector_reference<const utf8* const> listName, const utf8* pOwnerName, ValidationContext& context ) const;

        const vector<StatValue>& getValues() const { return _listValue; }
        bool                     isEmpty() const { return _listValue.empty(); }
        size_t                   getCount() const { return _listValue.size(); }

        /**
         * @brief 이름 → 값 목록(넣은 순서)을 씁니다(리플렉션 상태 칸 — 빈 이름은 읽기 검사가 거절한다).
         *        `writeState` 의 바이트로 바꿉니다. 깨졌으면 false 이고 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(이름이 빈 값). 블록을 칸으로 든 형식의 상태 · 데이터 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        /** @brief 이름의 값 칸이고, 없으면 0 으로 덧붙인 칸입니다(`setValue` · `addValue` 가 함께 쓴다). */
        float32& getOrCreateValue( const hashed_string& name );

    private:
        PROPERTY( RuntimeState )
        ExtraAttributeList<StatValue> _listValue{};
    };

    /**
     * @brief 랭크마다 자라는 능력치입니다. 자식 `<Stats>` 가 랭크 1 의 값이고 `<PerRank>` 가 랭크 2 부터 랭크마다 더하는 값이다.
     * @details 한 판의 선택지(`RunUpgradeDef`)와 가면(`ActionMaskDef`)이 물려받아 같은 꼴로 적는다.
     */
    REFLECT()
    struct SW_GAME_API RankStatBlock
    {
        REFLECT_BODY();

        PROPERTY( Name = "Stats" )
        StatBlock _stats{};
        PROPERTY( Name = "PerRank" )
        StatBlock _statsPerRank{};

        /** @brief @p rank 에서의 값을 이루는 블록을 배율과 함께 @p visit( 블록, 배율 ) 로 넘깁니다. 랭크 0 이하면 부르지 않습니다. */
        template <typename Visitor>
        void forEachStats( int32 rank, Visitor&& visit ) const
        {
            if ( rank <= 0 )
                return;
            visit( _stats, 1.0f );
            visit( _statsPerRank, static_cast<float32>( rank - 1 ) );
        }
        /** @brief @p rank 에서의 값을 @p outStats 에 더합니다. 랭크 0 이하면 아무것도 더하지 않습니다. */
        void addStats( int32 rank, StatBlock& outStats ) const;
        /** @brief `addStats` 의 @p name 값만 @p inoutValue 에 더합니다. 블록을 새로 짓지 않습니다. */
        void addStat( int32 rank, const hashed_string& name, float32& inoutValue ) const;
        /** @brief 두 벌의 이름을 모두 봅니다(`StatBlock::validateNames`). */
        [[nodiscard]] bool validateStatNames( vector_reference<const utf8* const> listName, const utf8* pOwnerName, ValidationContext& context ) const;
    };
} // namespace sw
