/**
 * @file XMLReadUtil.h
 * @brief 손으로 읽는 데이터 XML 의 공통 읽기: 문서 · 루트 찾기, 이름 · 이름 목록, 실수 묶음, 범위 있는 숫자 · 불리언 속성입니다(커브는 `GameDataXML::readFloatCurve`, 같은 티어인 Utility 를 못 본다).
 * @details 캐릭터 데이터(`CharacterDataReader`), 게임 데이터 표(`GameDataXML`), 키트 데이터가 같은 몸통을 각자 적던 것을 한 곳에 둡니다.
 *          앞 묶음(`loadRoot` · `parseRoot` · `readFloatList`)은 무엇이 실패했는지만 돌려주고 알리지 않습니다.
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

#include "Engine/Content/AssetID.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    class AssetReadOrigin;
    class ValidationContext;
    struct quaternion;

    /**
     * @enum XMLRootStatus
     * @brief `XMLReadUtil::loadRoot` · `parseRoot` 의 결과입니다.
     */
    enum class XMLRootStatus : uint8
    {
        Found,       ///< 루트 원소를 찾았다
        NotLoaded,   ///< 읽지 못했거나 구문 오류다 — 이유는 `XMLDocument::getLastError`
        RootMissing, ///< 문서는 읽었지만 그 이름의 루트 원소가 없다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct XMLReadUtil
     * @brief 데이터 XML 읽기 도우미입니다(전부 static). 알리는 읽기는 검사 문맥에 적는다(파일 머리 주석).
     */
    struct SW_API XMLReadUtil
    {
        /**
         * @brief 데이터 XML 목록 값(이름 · 숫자 · 태그)의 구분자입니다 — 쉼표 · 세미콜론 · 세로줄 · 공백 · 탭 · 줄바꿈. 데이터 목록을 가르는 자리는 모두 이것을 쓴다.
         * @details 예전에는 자리마다 달랐다(",; " · ",;| " · " ,\t\n\r") — 같은 글이 카탈로그마다 다르게 갈렸다. 그 합집합이라 이전 데이터가 모두 그대로 읽힌다.
         *          그래서 목록 읽기(`parseNameList` · `appendNameList` · `forEachNamedNumber`)는 구분자를 받지 않는다. 언리얼 `TArray` 텍스트 가져오기는 쉼표만 받지만,
         *          여기는 사람이 손으로 쓰는 XML 이라 공백 · 줄바꿈도 받는다. 플래그 합(`Albedo|Material`)은 목록이 아니라 열거 플래그 칸이 따로 읽는다.
         */
        static constexpr const utf8* kListSeparators = ",;| \t\r\n";

        /**
         * @brief 경로(에셋 상대 또는 절대)의 문서를 읽고 루트 원소를 찾습니다.
         * @param pRootName 루트 원소 이름입니다(코드의 철자, 비교는 `XMLNode::isSameName`).
         * @param pOutOrigin 있으면 실제로 읽은 자리를 받습니다(`XMLDocument::loadAsset`).
         */
        [[nodiscard]] static XMLRootStatus loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot,
                                                     AssetReadOrigin* pOutOrigin = nullptr );
        /** @brief 텍스트를 파싱하고 루트 원소를 찾습니다. @p sourceName 은 구문 오류에 적는 이름입니다. */
        [[nodiscard]] static XMLRootStatus parseRoot( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName,
                                                      XMLNode& outRoot );
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글로 `parseRoot` 합니다(`XMLDocument::parseAssetText`). */
        [[nodiscard]] static XMLRootStatus parseAssetRoot( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot );
        /** @brief `1,2,3` 처럼 `kListSeparators` 로 가른 숫자 글을 정확히 @p count 개 읽습니다. 개수가 다르거나 숫자가 아닌 토큰이 있으면 false 이고 @p pOutValue 는 그대로입니다. */
        [[nodiscard]] static bool readFloatList( string_view text, float32* pOutValue, uint32 count );
        /** @brief 숫자 @p count 개를 `readFloatList` 가 읽는 글(쉼표로 이은 가장 짧은 표기)로 씁니다. */
        static string makeFloatListText( const float32* pValue, uint32 count );

        // ------------------------------------------------------------------------------
        // 알리는 읽기 — 아래는 실패를 검사 문맥에 적고 bool 을 돌려준다(게임 데이터 표 · 키트 데이터가 같은 문구로 알리게). 로그는 부르는 쪽의 `report` 다.
        // ------------------------------------------------------------------------------

        /**
         * @brief 에셋 @p assetID 를 XML 글로 읽습니다. 팩의 이진 쿠킹본(`XMLBinary`)이면 글로 되살리고, 깨진 쿠킹본이면 오류를 남기고 false 입니다.
         * @details 문서로 읽기만 하면 `XMLDocument::loadAsset` 다(쿠킹본을 그대로 읽는다). 이것은 글을 고쳐 합치는 자리(부모 · 덮어쓰기 층)의 입구다. 쿠킹본은 고쳐 쓸 수 없어
         *          글로 되살리지 않은 층은 부모를 적지 못하고 원본을 통째로 갈아 끼운다.
         */
        [[nodiscard]] static bool readText( const AssetID& assetID, string& outText );
        /**
         * @brief `loadRoot` 를 하고 실패하면 @p context 에 경고를 적습니다.
         * @details @p context 의 출처 이름은 실제로 읽은 경로가 된다(`ValidationContext::setSource`). 이후 결과가 어느 파일인지 가리킨다.
         */
        [[nodiscard]] static bool loadRootOrWarn( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, ValidationContext& context );
        /** @brief `parseRoot` 를 하고 실패하면 @p context 에 경고를 적습니다. 구문 오류에 적는 이름은 @p context 의 출처 이름입니다. 테스트와 에디터 미리보기가 씁니다. */
        [[nodiscard]] static bool parseRootOrWarn( XMLDocument& outDocument, string_view xmlText, ValidationContext& context, const utf8* pRootName, XMLNode& outRoot );
        /**
         * @brief 에셋 @p assetID 를 열어 루트 @p pRootName 을 찾고 @p fnRead 로 읽은 뒤 문맥을 한 번 알립니다. 손으로 읽는 XML 파일의 로드 입구입니다.
         * @details @p fnRead 는 `bool( const XMLDocument& document, const XMLNode& root, ValidationContext& context )` 이고 루트를 찾았을 때만 부른다.
         *          루트가 없거나 @p fnRead 가 false 이거나 문맥에 오류가 하나라도 남으면 false 다(카탈로그 판정 `XMLCatalogLoader::readAndValidate` 와 같다).
         *          실패할 때 쓰던 값을 두려면 바깥을 `StagedRead::into` 로 감싼다(판정이 끝난 뒤에 옮긴다).
         */
        template <typename TRead>
        [[nodiscard]] static bool readAssetDocument( const AssetID& assetID, const utf8* pRootName, const TRead& fnRead )
        {
            return readAssetDocument( assetID, pRootName, &fnRead, &XMLReadUtil::invokeDocumentRead<TRead> );
        }
        /** @brief `readAssetDocument` 의 떼어 낸 글 판입니다(테스트 · 에디터 미리 보기). @p sourceName 은 문맥의 출처 이름입니다. */
        template <typename TRead>
        [[nodiscard]] static bool readDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, const TRead& fnRead )
        {
            return readDetachedDocument( xmlText, sourceName, pRootName, &fnRead, &XMLReadUtil::invokeDocumentRead<TRead> );
        }
        /** @brief 루트만 보는 읽기 멤버 @p pfnReadRoot( root, context ) 를 @p owner 에 부르는 `readAssetDocument` 입니다. 에셋 판과 글 판이 같은 멤버를 넘긴다. */
        template <typename TOwner>
        [[nodiscard]] static bool readAssetDocument( const AssetID& assetID, const utf8* pRootName, TOwner& owner, bool ( TOwner::*pfnReadRoot )( const XMLNode&, ValidationContext& ) )
        {
            return readAssetDocument( assetID, pRootName, [&owner, pfnReadRoot]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
            { return ( owner.*pfnReadRoot )( root, context ); } );
        }
        /** @brief 루트만 보는 읽기 멤버를 넘기는 `readDetachedDocument` 입니다. */
        template <typename TOwner>
        [[nodiscard]] static bool readDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, TOwner& owner,
                                                        bool ( TOwner::*pfnReadRoot )( const XMLNode&, ValidationContext& ) )
        {
            return readDetachedDocument( xmlText, sourceName, pRootName, [&owner, pfnReadRoot]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
            { return ( owner.*pfnReadRoot )( root, context ); } );
        }

        /** @brief 원소 이름 @p name 이 @p pElement 와 같은 이름인지(`XMLNode::isSameName` 과 같은 규칙) 답합니다. 원소 이름으로 갈라 읽을 때 씁니다. */
        [[nodiscard]] static bool isElement( string_view name, const utf8* pElement ) { return hashed_string::matchesWrittenName( name, pElement ); }
        /** @brief `id` 속성을 반환합니다. 없거나 비면 "<원소> without an id - skipped" 를 @p context 에 경고로 적고 nullptr 를 반환합니다. */
        static const utf8* findRequiredID( const XMLNode& node, ValidationContext& context );

        /**
         * @brief 속성 @p pAttribute 하나를 형식 @p T 로 읽어 @p inoutValue 에 넣습니다. 데이터 XML 의 손 읽기는 모두 이 한 입구를 거친다.
         * @details 없으면 @p requirement 가 정한다: `Optional` 은 @p inoutValue 를 두고 true(기본값은 정의의 초기값이고 여기서 정하지 않는다),
         *          `Required` 는 `Xml.MissingRequired` 오류와 false 다. 있는데 읽히지 않으면 원소 · 속성 이름과 함께 오류를 적고 false 이며 @p inoutValue 는 그대로다.
         *          @p T 는 다음 중 하나다(그 밖은 링크 오류).
         *          - `int32` · `uint32` · `float32` · `bool`: `XMLNode::readAttribute` 의 문법. 범위가 있는 숫자는 `XMLNode::readAttributeInRange` 다.
         *          - `float2` · `float3` · `float4`: `kListSeparators` 로 가른 정확히 2 · 3 · 4 개의 실수(`parseFloat2` · `parseFloat3` · `parseFloat4`).
         *          - `quaternion`: 도 단위 "피치 요 롤" 세 수(`quaternion::makeFromYawPitchRoll` 과 같은 배치).
         *          - `hashed_string`: 앞뒤 공백을 뺀 이름. 비었으면(공백뿐이어도) 없는 것이다. 빈 이름의 철자(`none`, 대소문자 무시)는 오류다 —
         *            이름은 "적지 않음"과 값 "none" 을 가를 수 없다. 그 글이 뜻을 가지는 속성(열거형 · 경로)은 글(`XMLNode::findAttribute`)로 읽는다.
         *          - `vector<hashed_string>`: `kListSeparators` 로 가른 이름 목록(비우고 채운다). 빈 이름의 철자는 오류이고 목록은 그대로다.
         */
        template <typename T>
        [[nodiscard]] static bool readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context, T& inoutValue );
        /** @brief `readAttribute<bool>` 의 `uint8` 표시(`SW_TRUE` · `SW_FALSE`) 판입니다. */
        [[nodiscard]] static bool readFlag( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context, uint8& inoutFlag );
        /**
         * @brief `kListSeparators` 로 가른 토큰 정확히 @p Count 개를 @p parse( token, int32& ) 로 읽어 @p inoutArrValue 에 넣습니다("39 52 43" · "1 1 - 2").
         * @details 없거나 빈 글이면 `readAttribute` 와 같은 규칙이다(`Xml.MissingRequired`). 개수가 다르거나 @p parse 가 거절한 토큰이 있으면
         *          `Xml.AttributeShapeMismatch`(글에 @p pShape)와 false 이고 @p inoutArrValue 는 그대로다. 토큰 문법(하한 · `-` · 등급 글자)은 @p parse 가 정한다.
         */
        template <size_t Count, typename TParse>
        [[nodiscard]] static bool readIntArray( const XMLNode& node, const utf8* pAttribute, Requirement requirement, const utf8* pShape, ValidationContext& context,
                                                TParse&& parse, int32 ( &inoutArrValue )[Count] )
        {
            const string_view text = node.getAttributeText( pAttribute );
            if ( text.empty() )
                return acceptMissingAttribute( node, pAttribute, requirement, context );
            int32  arrValue[Count] = {};
            size_t count           = 0;
            bool   bValid          = true;
            StringUtil::forEachToken( text, kListSeparators, [&]( string_view token )
            {
                bValid = bValid && count < Count && parse( token, arrValue[count] );
                ++count;
            } );
            if ( bValid == false || count != Count )
                return reportShapeMismatch( node, pAttribute, text, pShape, context );
            std::copy( arrValue, arrValue + Count, inoutArrValue );
            return true;
        }

        /**
         * @brief `kListSeparators` 로 나뉜 이름 목록을 @p outListName 에 채웁니다. 먼저 목록을 비웁니다.
         * @details 기존 항목을 두고 덧붙이려면 `appendNameList` 를 쓴다. 빈 이름의 철자(`none`)는 @p context 에 오류로 적고 넣지 않는다.
         *          속성 하나를 목록으로 읽을 때는 `readAttribute<vector<hashed_string>>` 다(없을 때 · 오류일 때 목록을 두는 규칙이 같다).
         */
        static void parseNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName );
        /** @brief `parseNameList` 와 같지만 목록을 비우지 않고 뒤에 덧붙입니다. */
        static void appendNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName );

        /**
         * @brief `kListSeparators` 로 나뉜 실수를 하나 이상 @p maxCount 개 이하로 읽습니다.
         * @details 하나도 없거나 @p maxCount 를 넘거나 숫자가 아닌 토큰이 있으면 false 이고 @p outListValue 는 그대로입니다. 개수가 정해져 있으면 `parseFloat2` · `parseFloat3` · `parseFloat4` 를 쓴다.
         */
        [[nodiscard]] static bool parseFloatList( string_view text, uint32 maxCount, vector<float32>& outListValue );
        /**
         * @brief "x y" 처럼 정확히 두 실수를 읽습니다(`kListSeparators`). 개수가 모자라거나 남거나 숫자가 아닌 토큰이 있으면 false 이고 @p outValue 는 그대로입니다.
         * @details 빠진 성분을 기본값으로 메우지 않으므로 호출부가 실패를 로드 오류로 올려야 한다. `parseFloat3` · `parseFloat4` 도 같다.
         */
        [[nodiscard]] static bool parseFloat2( string_view text, float2& outValue );
        /** @brief "x y z" 처럼 정확히 세 실수를 읽습니다. 규칙은 `parseFloat2` 와 같습니다. */
        [[nodiscard]] static bool parseFloat3( string_view text, float3& outValue );
        /** @brief "r g b a" 처럼 정확히 네 실수를 읽습니다. 규칙은 `parseFloat2` 와 같습니다. */
        [[nodiscard]] static bool parseFloat4( string_view text, float4& outValue );

        /** @brief `forEachNamedNumber` 에서 토큰에 콜론(`:값`)이 없을 때의 처리입니다. */
        enum class MissingValue : uint8
        {
            UseDefault, //!< 기본값으로 읽고 유효로 친다("stance" = "stance:1").
            Reject,     //!< 값이 꼭 있어야 한다. 유효하지 않은 토큰으로 넘긴다.
        };

        /**
         * @brief `kListSeparators` 로 가른 "이름:숫자" 토큰 목록("spearman:3,archer:2")을 읽어 토큰마다 @p callback( token, name, value, bValid ) 을 부릅니다. 할당하지 않습니다.
         * @details @p TValue 는 `int32` 또는 `float32` 이다(`StringUtil::parseInt` · `parseFloat`). 숫자가 읽히지 않거나 @p missing 이 `Reject` 인데 콜론이 없으면
         *          @p value 는 @p defaultValue, @p bValid 는 false 다. 경고와 범위 제한은 호출부가 한다(경고에 카탈로그 문맥이 들어가야 한다).
         * @code
         *     XMLReadUtil::forEachNamedNumber( text, 1, XMLReadUtil::MissingValue::UseDefault,
         *                                      [&]( string_view token, string_view name, int32 count, bool bValid ) { ... } );
         * @endcode
         */
        template <typename TValue, typename TCallback>
        static void forEachNamedNumber( string_view text, TValue defaultValue, MissingValue missing, TCallback&& callback )
        {
            static_assert( std::is_same_v<TValue, int32> || std::is_same_v<TValue, float32>, "forEachNamedNumber reads int32 or float32" );
            StringUtil::forEachToken( text, kListSeparators, [&]( string_view token )
            {
                const size_t      colon = token.find( ':' );
                const string_view name  = colon == string_view::npos ? token : token.substr( 0, colon );
                TValue            value = defaultValue;
                bool              bValid{ missing == MissingValue::UseDefault };
                if ( colon != string_view::npos )
                {
                    if constexpr ( std::is_same_v<TValue, int32> )
                        bValid = StringUtil::parseInt( token.substr( colon + 1 ), value );
                    else
                        bValid = StringUtil::parseFloat( token.substr( colon + 1 ), value );
                    if ( bValid == false )
                        value = defaultValue;
                }
                callback( token, name, value, bValid );
            } );
        }

    private:
        /** @brief 문서 읽기의 몸통을 템플릿 밖에 두려고 읽기 함수를 지운 꼴입니다(`ValidationContext` 는 .cpp 에서만 완전하다). */
        using DocumentReadFunction = bool ( * )( const void* pRead, const XMLDocument& document, const XMLNode& root, ValidationContext& context );
        template <typename TRead>
        static bool invokeDocumentRead( const void* pRead, const XMLDocument& document, const XMLNode& root, ValidationContext& context )
        {
            return ( *static_cast<const TRead*>( pRead ) )( document, root, context );
        }
        [[nodiscard]] static bool readAssetDocument( const AssetID& assetID, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead );
        [[nodiscard]] static bool readDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead );
        /** @brief 없는 속성의 판정입니다. 선택이면 true, 필수면 `Xml.MissingRequired` 와 false 입니다. */
        [[nodiscard]] static bool acceptMissingAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context );
        /** @brief 속성 글의 모양이 @p pShape 와 다르다고 `Xml.AttributeShapeMismatch` 를 적고 false 를 돌려줍니다. */
        [[nodiscard]] static bool reportShapeMismatch( const XMLNode& node, const utf8* pAttribute, string_view text, const utf8* pShape, ValidationContext& context );
    };

    // `readAttribute` 가 받는 형식이다(XMLReadUtil.cpp 가 인스턴스화한다).
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<int32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, int32& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<uint32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, uint32& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<float32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float32& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<bool>( const XMLNode&, const utf8*, Requirement, ValidationContext&, bool& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<float2>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float2& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<float3>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float3& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<float4>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float4& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<quaternion>( const XMLNode&, const utf8*, Requirement, ValidationContext&, quaternion& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<hashed_string>( const XMLNode&, const utf8*, Requirement, ValidationContext&, hashed_string& );
    extern template SW_API_EXTERN_TEMPLATE bool XMLReadUtil::readAttribute<vector<hashed_string>>( const XMLNode&, const utf8*, Requirement, ValidationContext&, vector<hashed_string>& );
} // namespace sw
