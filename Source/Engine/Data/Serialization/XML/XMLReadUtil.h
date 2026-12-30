/**
 * @file XMLReadUtil.h
 * @brief 데이터 XML 값의 공통 읽기: 실수 묶음 글, 손으로 읽는 속성 하나입니다. 문서와 루트를 여는 입구는 `DataDocumentUtil` 이다. 데이터 표의 칸은 여기가 아니라 `PROPERTY` 구조체(`XMLFields::readProperties`)로 읽습니다.
 * @details 캐릭터 데이터(`CharacterDataReader`), 게임 데이터 표(`GameDataXML`), 키트 데이터가 같은 몸통을 각자 적던 것을 한 곳에 둡니다.
 *          검사 문맥(`ValidationContext`)을 받는 읽기는 실패를 원소 · 속성 이름과 함께 문맥에 적고 bool 을 돌려줍니다. 로그는 읽기를 끝낸 자리가 `report` 로 한 번 낸다
 *          (언리얼 `FDataValidationContext` 와 같은 자리). 한 읽기 안에서 바로 로그와 문맥이 섞이지 않게, 문맥을 받지 않는 알리는 읽기는 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    class AssetID;
    class ValidationContext;
    struct quaternion;

    /**
     * @struct XMLReadUtil
     * @brief 데이터 XML 읽기 도우미입니다(전부 static). 알리는 읽기는 검사 문맥에 적는다(파일 머리 주석).
     */
    struct SW_API XMLReadUtil
    {
        /**
         * @brief 데이터 XML 목록 값(이름 · 숫자 · 태그)의 구분자입니다 — 쉼표 · 세미콜론 · 세로줄 · 공백 · 탭 · 줄바꿈. 데이터 목록을 가르는 자리는 모두 이것을 쓴다.
         * @details 예전에는 자리마다 달랐다(",; " · ",;| " · " ,\t\n\r") — 같은 글이 카탈로그마다 다르게 갈렸다. 그 합집합이라 이전 데이터가 모두 그대로 읽힌다.
         *          그래서 목록 읽기(`XMLFields` 의 목록 칸 · `parseFloatList`)는 구분자를 받지 않는다. 언리얼 `TArray` 텍스트 가져오기는 쉼표만 받지만,
         *          여기는 사람이 손으로 쓰는 XML 이라 공백 · 줄바꿈도 받는다. 플래그 합(`Albedo|Material`)은 목록이 아니라 열거 플래그 칸이 따로 읽는다.
         */
        static constexpr const utf8* kListSeparators = ",;| \t\r\n";

        /** @brief 숫자 @p count 개를 `readAttribute` 의 실수 묶음이 읽는 글(쉼표로 이은 가장 짧은 표기)로 씁니다. */
        static string makeFloatListText( const float32* pValue, uint32 count );

        // ------------------------------------------------------------------------------
        // 알리는 읽기 — 아래는 실패를 검사 문맥에 적고 bool 을 돌려준다(게임 데이터 표 · 키트 데이터가 같은 문구로 알리게). 로그는 부르는 쪽의 `report` 다.
        // ------------------------------------------------------------------------------

        /**
         * @brief 에셋 @p assetID 를 XML 글로 읽습니다. 팩의 이진 쿠킹본(`XMLBinary`)이면 글로 되살리고, 깨진 쿠킹본이면 오류를 남기고 false 입니다.
         * @details 문서로 읽기만 하면 `DataDocumentUtil::loadAsset` 이다(쿠킹본을 그대로 읽는다). 이것은 글을 고쳐 합치는 자리(부모 · 덮어쓰기 층)의 입구다. 쿠킹본은 고쳐 쓸 수 없어
         *          글로 되살리지 않은 층은 부모를 적지 못하고 원본을 통째로 갈아 끼운다.
         */
        [[nodiscard]] static bool readText( const AssetID& assetID, string& outText );
        /**
         * @brief 속성 @p pAttribute 하나를 형식 @p T 로 읽어 @p inoutValue 에 넣습니다. 데이터 XML 의 손 읽기는 모두 이 한 입구를 거친다.
         * @details 없으면 @p requirement 가 정한다: `Optional` 은 @p inoutValue 를 두고 true(기본값은 정의의 초기값이고 여기서 정하지 않는다),
         *          `Required` 는 `Xml.MissingRequired` 오류와 false 다. 있는데 읽히지 않으면 원소 · 속성 이름과 함께 오류를 적고 false 이며 @p inoutValue 는 그대로다.
         *          @p T 는 다음 중 하나다(그 밖은 링크 오류).
         *          - `int32` · `uint32` · `float32` · `bool`: `XMLNode::readAttribute` 의 문법. 범위가 있는 숫자는 `XMLNode::readAttributeInRange` 다.
         *          - `float2` · `float3` · `float4`: `kListSeparators` 로 가른 정확히 2 · 3 · 4 개의 실수.
         *          - `quaternion`: 도 단위 "피치 요 롤" 세 수(`quaternion::makeFromYawPitchRoll` 과 같은 배치).
         *          - `hashed_string`: 앞뒤 공백을 뺀 이름. 비었으면(공백뿐이어도) 없는 것이다. 빈 이름의 철자(`none`, 대소문자 무시)는 오류다 —
         *            이름은 "적지 않음"과 값 "none" 을 가를 수 없다. 그 글이 뜻을 가지는 속성(열거형 · 경로)은 글(`XMLNode::findAttribute`)로 읽는다.
         *          - `vector<hashed_string>`: `kListSeparators` 로 가른 이름 목록(비우고 채운다). 빈 이름의 철자는 오류이고 목록은 그대로다.
         */
        template <typename T>
        [[nodiscard]] static bool readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context, T& inoutValue );
        /**
         * @brief `kListSeparators` 로 나뉜 실수를 하나 이상 @p maxCount 개 이하로 읽습니다.
         * @details 하나도 없거나 @p maxCount 를 넘거나 숫자가 아닌 토큰이 있으면 false 이고 @p outListValue 는 그대로입니다. 개수가 정해져 있으면 `StringUtil::parseExactFloats` · `parseFloat3` 을 쓴다.
         */
        [[nodiscard]] static bool parseFloatList( string_view text, uint32 maxCount, vector<float32>& outListValue );
        /**
         * @brief "x y z" 처럼 정확히 세 실수를 읽습니다(`kListSeparators`). 개수가 모자라거나 남거나 숫자가 아닌 토큰이 있으면 false 이고 @p outValue 는 그대로입니다.
         * @details 빠진 성분을 기본값으로 메우지 않으므로 호출부가 실패를 로드 오류로 올려야 한다.
         */
        [[nodiscard]] static bool parseFloat3( string_view text, float3& outValue );
    };

    // `readAttribute` 가 받는 형식이다(XMLReadUtil.cpp 가 인스턴스화한다).
    /** @brief `XMLReadUtil::readAttribute` 가 받는 값 형식 목록입니다. extern 선언과 XMLReadUtil.cpp 의 명시적 인스턴스화가 이 한 목록을 펼친다. */
#define SW_XML_READ_ATTRIBUTE_TYPE_LIST( X ) X( int32 ) X( uint32 ) X( float32 ) X( bool ) X( float2 ) X( float3 ) X( float4 ) X( quaternion ) X( hashed_string ) X( vector<hashed_string> )
#define SW_XML_EXTERN_READ_ATTRIBUTE( Type ) \
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<Type>( const XMLNode&, const utf8*, Requirement, ValidationContext&, Type& );
    SW_XML_READ_ATTRIBUTE_TYPE_LIST( SW_XML_EXTERN_READ_ATTRIBUTE )
#undef SW_XML_EXTERN_READ_ATTRIBUTE
} // namespace sw
