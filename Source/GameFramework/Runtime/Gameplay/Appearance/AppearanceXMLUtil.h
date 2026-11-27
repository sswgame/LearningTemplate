/**
 * @file AppearanceXMLUtil.h
 * @brief 외형 데이터 XML 의 공통 읽기 함수입니다. 알 수 없는 속성과 원소는 오류로 처리하고, 이름 목록, 소켓 배치, 태그를 읽습니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    struct AppearancePlacement;

    class ValidationContext;
    class TagContainer;
    class XMLNode;
    struct TypeInfo;

    /**
     * @struct AppearanceXMLUtil
     * @brief 외형 카탈로그들이 함께 쓰는 XML 읽기 함수입니다. 사람이 고치는 데이터이므로 알 수 없는 이름은 모두 오류입니다. 철자를 틀린 속성이 조용히 기본값으로 처리되는 것을 막기 위해서입니다.
     */
    struct SW_GF_API AppearanceXMLUtil
    {
        /**
         * @brief 원소 @p node 의 속성을 리플렉션 칸 구조체 하나로 읽습니다(`XMLFields::readProperties`). 오류(모르는 속성 · 필수 · 값 · 범위)는 @p context 에 쌓인다.
         * @details 외형 카탈로그는 오류를 모았다가 로드 끝에 한꺼번에 낸다 — 캐릭터 데이터 읽개(`CharacterDataReader::readProperties`)와 같은 길이다.
         *          @p listHandRead 의 속성(이름 목록 · 배치처럼 칸 하나로 담지 않는 값)은 부르는 쪽이 따로 읽는다.
         * @return 오류가 하나도 없으면 true 입니다.
         */
        static bool readProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, string_view sourceName,
                                    std::initializer_list<string_view> listHandRead );
        /** @brief `readProperties` 의 타입 지정 버전입니다(`TDef::StaticType()`). */
        template <typename TDef>
        static bool readProperties( const XMLNode& node, TDef& outDef, ValidationContext& context, string_view sourceName, std::initializer_list<string_view> listHandRead = {} )
        {
            return readProperties( node, &outDef, *TDef::StaticType(), context, sourceName, listHandRead );
        }
        /** @brief 테이블에 없는 속성마다 오류를 추가합니다. 모두 아는 속성이면 true 입니다. */
        template <size_t Count>
        static bool reportUnknownAttributes( const XMLNode& node, const utf8* const ( &arrKnown )[Count], ValidationContext& context, string_view sourceName )
        {
            return reportUnknownAttributes( node, arrKnown, static_cast<uint32>( Count ), context, sourceName );
        }
        static bool reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnownName, uint32 knownCount, ValidationContext& context, string_view sourceName );
        /** @brief "알 수 없는 원소" 오류를 추가합니다. */
        static void reportUnknownChild( const XMLNode& parent, const XMLNode& child, ValidationContext& context, string_view sourceName );

        /**
         * @brief 필수 이름 속성을 읽습니다. 없거나 비었거나 글 `none` 이면 @p context 에 오류를 더하고 빈 이름을 돌려줍니다.
         * @details 오류가 보고서에 남으므로 부르는 쪽이 빈 이름을 걸러 넣지 않더라도 로드는 실패한다. 걸러 넣지 않는 것은 부르는 쪽 몫이다(`name.empty()`).
         */
        static hashed_string readRequiredName( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, string_view sourceName );
        /** @brief 쉼표나 세미콜론으로 나뉜 이름 목록을 읽어 @p outListName 에 추가합니다. */
        static void readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName, ValidationContext& context );
        /**
         * @brief 선택 속성을 "x y z" 정확히 세 실수로 읽습니다. 속성이 없으면 @p inoutValue 를 그대로 둡니다(호출부가 초기값을 정한다).
         * @details 있는데 정확히 세 실수가 아니면 @p context 에 오류를 더하고 @p inoutValue 는 그대로입니다. 모자란 성분을 기본값으로 메우지 않는다.
         */
        static void readOptionalFloat3( const XMLNode& node, const utf8* pAttribute, float3& inoutValue, ValidationContext& context, string_view sourceName );
        /** @brief 선택 속성을 "r g b a" 정확히 네 실수로 읽습니다. 규칙은 `readOptionalFloat3` 와 같습니다. */
        static void readOptionalFloat4( const XMLNode& node, const utf8* pAttribute, float4& inoutValue, ValidationContext& context, string_view sourceName );
        /**
         * @brief 선택 실수 속성을 읽습니다. 없으면 @p inoutValue 를 둡니다(호출부 Def 의 초기값이 기본값).
         * @details 깨졌거나 [@p minValue, @p maxValue] 밖이면 @p context 에 오류를 더하고 @p inoutValue 는 그대로입니다(자르지 않는다).
         */
        static void readOptionalFloat( const XMLNode& node, const utf8* pAttribute, float32 minValue, float32 maxValue, float32& inoutValue, ValidationContext& context,
                                       string_view sourceName );
        /** @brief `readOptionalFloat` 의 정수 버전입니다. */
        static void readOptionalInt( const XMLNode& node, const utf8* pAttribute, int32 minValue, int32 maxValue, int32& inoutValue, ValidationContext& context,
                                     string_view sourceName );
        /** @brief 필수 속성을 "r g b a" 정확히 네 실수로 읽습니다. 속성이 없거나 읽히지 않으면 @p context 에 오류를 더합니다. */
        static void readRequiredFloat4( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName );
        /**
         * @brief 필수 셰이더 파라미터 값을 "x", "x y", "x y z", "x y z w" 중 하나로 읽습니다. 모자란 성분은 0 이다.
         * @details 파라미터가 스칼라인지 색인지는 읽는 때 알 수 없어 1~4 개를 받는다. 없거나 숫자가 아닌 토큰이 있거나 다섯 개 이상이면 @p context 에 오류를 더한다.
         */
        static void readRequiredShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName );
        /** @brief @p pSocketAttribute 의 소켓 후보 목록과 `offset`, `rotation` 을 읽습니다. 적지 않은 `offset` · `rotation` 은 0 이고, 틀리게 적으면 @p context 에 오류를 더합니다. */
        static void readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, ValidationContext& context, string_view sourceName );
        /** @brief 쉼표로 나뉜 계층 태그를 추가합니다(`Helmet.FullFace, Armor.Heavy`). */
        static void readTags( const XMLNode& node, const utf8* pAttribute, TagContainer& outTags );
    };
} // namespace sw
