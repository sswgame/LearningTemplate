/**
 * @file CustomizationValueSet.h
 * @brief 꾸미기 값 집합입니다. 매개변수 이름마다 값(슬라이더, 색, 고른 항목)을 둡니다. 캐릭터 프리셋과 아이템 인스턴스가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 꾸미기 값 하나입니다. 종류(슬라이더, 색, 고르기, 부착)는 값이 아니라 스키마(`CustomizationSchema`)가 압니다.
     * @details 슬라이더는 `_number._x`, 색은 `_number` 의 rgba, 고르기 · 부착은 `_option` 을 씁니다. 반사는 외형 선택(`AppearanceSelection`)의 되돌리기 바이트 셈이 쓴다.
     */
    REFLECT()
    struct SW_GAME_API CustomizationValue
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _parameter{};
        PROPERTY()
        hashed_string _option{}; ///< 고르기 · 부착에서 고른 항목 이름
        PROPERTY()
        float4 _number{}; ///< 슬라이더(x) · 색(rgba)

        bool operator==( const CustomizationValue& other ) const
        {
            return _parameter == other._parameter && _option == other._option && _number == other._number;
        }
    };

    class ValidationContext;

    /**
     * @class CustomizationValueSet
     * @brief 넣은 순서를 지키는 작은 이름 → 꾸미기 값 목록입니다(보통 수십 개 안이라 선형 조회).
     * @details 값은 스키마의 범위와 간격에 맞추기 전의 것일 수 있습니다. 해석기(`ResolvedAppearance`)가 스키마로 정규화한 뒤 씁니다.
     *          스키마 판(`getSchemaVersion`): 값을 쓴 스키마의 판입니다. 세이브 · 공유 코드가 함께 싣고, 스키마가 바뀐 뒤 읽으면 `CustomizationSchemaDef::migrate` 가
     *          판을 차례로 올린다(이름 바꾸기 · 채널 나누기 · 팔레트 번호 → 색). 판이 없으면(nullopt) 아직 찍지 않은 값 — 이 실행이 읽은 스키마(콘텐츠 · 코드)로 만든 값이라 지금 판으로 읽는다. 첫 판은 0 이다.
     *          스키마를 아는 자리(`applyValue` · `normalize` · `migrate` · 공유 코드 읽기)가 판을 찍는다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API CustomizationValueSet
    {
    public:
        REFLECT_BODY();

        void setValue( const CustomizationValue& value );
        void setNumber( const hashed_string& parameter, float32 value );
        void setColor( const hashed_string& parameter, const float4& color );
        void setOption( const hashed_string& parameter, const hashed_string& option );
        /** @brief 값을 지웁니다. 있었으면 true 입니다. */
        [[nodiscard]] bool removeValue( const hashed_string& parameter );
        /** @brief @p other 의 값을 덮어씁니다(같은 이름은 바꾸고 없는 이름은 뒤에 붙인다). 비어 있던 집합은 @p other 의 판을 받습니다. */
        void overlay( const CustomizationValueSet& other );
        void clear()
        {
            _valueList.clear();
            _schemaVersion = nullopt;
        }
        /** @brief 값을 쓴 스키마의 판입니다. 없으면 판을 찍지 않은 값입니다. */
        const optional<uint32>& getSchemaVersion() const { return _schemaVersion; }
        void                    setSchemaVersion( const optional<uint32>& version ) { _schemaVersion = version; }

        const CustomizationValue* findValue( const hashed_string& parameter ) const;
        /** @brief 판과 이름 · 값이 모두 같은 집합인지입니다. 순서는 보지 않고, 판을 찍지 않은 쪽(지금 판)은 어느 판과도 맞는 것으로 봅니다. */
        bool isEquivalent( const CustomizationValueSet& other ) const;
        /** @brief 순서 · 판까지 그대로 같은 집합인지입니다(바뀐 것이 없는지 보는 판정). 뜻이 같은지는 `isEquivalent` 다. */
        bool                              operator==( const CustomizationValueSet& other ) const { return _valueList == other._valueList && _schemaVersion == other._schemaVersion; }
        const vector<CustomizationValue>& getValues() const { return _valueList; }
        bool                              isEmpty() const { return _valueList.empty(); }
        size_t                            getCount() const { return _valueList.size(); }
        /** @brief 읽기 검사입니다(이름이 빈 값 · 겹친 이름). 세이브 · 데이터에서 읽은 집합도 `setValue` 가 지키는 "이름마다 값 하나" 를 지켜야 한다. */
        void validateRead( ValidationContext& context ) const;

    private:
        CustomizationValue* findMutableValue( const hashed_string& parameter );

    private:
        PROPERTY()
        vector<CustomizationValue> _valueList{};
        PROPERTY()
        optional<uint32> _schemaVersion{};
    };
} // namespace sw
