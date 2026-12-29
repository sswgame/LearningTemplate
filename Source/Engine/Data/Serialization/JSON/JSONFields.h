/**
 * @file JSONFields.h
 * @brief JSON 객체 하나의 키를 리플렉션 구조체 하나로 읽는 창구입니다(`XMLFields` 의 JSON 짝).
 * @details 받는 키 · 필수 · 범위는 그 구조체의 `PROPERTY` 가 정본이다. 읽는 코드가 키를 손으로 늘어놓지 않는다.
 *          읽기 규칙은 `XMLFields` 와 같다. `readProperties` 는 적지 않은 칸을 형식의 기본값으로 되돌리고, 값을 물려받은 구조체(프리셋 상속 · 덮어쓰기) 위에 겹쳐 읽는 곳은 `overlayProperties` 다.
 *          `SecretText` 칸은 문서의 글을 중간 사본 없이 그 형식으로 옮기고(`JSONValue::readSecret`), 읽지 못해도 오류 글에 값을 싣지 않는다. 빈 비밀은 읽지 못한 값이다.
 *          그 밖의 꼴로 든 비밀(`vector<SecretText>` 같은 컨테이너, 비밀을 품은 구조체의 컨테이너, `SecretBytes` · `Secret32` 칸)은 값 없이 `JSONFields.SecretShapeUnsupported` 로 거절한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include <initializer_list>

namespace sw
{
    class JSONValue;

    struct ISequenceContainerWrapper;
    struct PropertyInfo;
    struct TypeInfo;

    /**
     * @struct JSONFields
     * @brief 리플렉션 스키마로 JSON 객체를 읽는 함수 묶음입니다.
     */
    struct SW_API JSONFields
    {
        /**
         * @brief `readProperties` 의 타입 지정 버전입니다. 새 `TDef{}` 에 읽어 돌려준다(`XMLFields::readProperties<TDef>` 와 같은 꼴, `PropertyReadResult`).
         * @param pfnOtherSchema 다른 읽기가 맡는 키를 답한다(`XMLFields::readProperties` 와 같은 꼴, 예: `&XMLFields::isFieldName<THead>`).
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const JSONValue& object, string_view sourceName, XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readKeys( object, &result._value, nullptr, *TDef::StaticType(), sourceName, {}, nullptr, pfnOtherSchema );
            return result;
        }
        /**
         * @brief 엔진 데이터 JSON 글 @p jsonText 의 뿌리 객체를 새 `TDef{}` 로 읽습니다(`readProperties` 규칙). 로더의 입구다 — 문서(`JSONDocument`)를 들지 않고 값은 모두 칸으로 받는다.
         * @details 구문 오류는 문서가, 객체가 아닌 뿌리 · 칸 오류는 칸 읽기가 @p sourceName 과 함께 로그로 알린다. 종류 키가 형식을 고르는 줄은 머리 구조체의
         *          열린 이름 목록(`ExtraAttributeList`)으로 받아 `readNamedValues` 로 그 종류의 구조체에 읽는다.
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readText( string_view jsonText, string_view sourceName )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readTextKeys( jsonText, sourceName, &result._value, *TDef::StaticType() );
            return result;
        }
        /** @brief 에셋 @p assetID 의 JSON 을 `readText` 처럼 읽습니다(`JSONDocument::loadAsset` — 낱개 파일 · 팩). 없는 에셋도 false 입니다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readAsset( const AssetID& assetID )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readAssetKeys( assetID, &result._value, *TDef::StaticType() );
            return result;
        }
        /**
         * @brief JSON 배열 글 @p jsonText 의 원소마다 새 `TRow{}` 에 읽어 @p outListRow 에 담습니다(`readProperties` 규칙, 오류 글의 출처는 `<sourceName>[<번호>]`).
         * @details 줄이 자기 형식의 줄 목록을 품는 나무(반복 · 고르기 단계)는 품은 목록을 열린 이름 목록(`ExtraAttributeList`)의 글로 받아 이 입구로 다시 읽는다 —
         *          자기 형식의 목록을 칸으로 든 구조체를 두지 않는다. 읽지 못한 줄이 있으면 false 이고 @p outListRow 는 그대로입니다.
         */
        template <typename TRow>
        [[nodiscard]] static bool readListText( string_view jsonText, string_view sourceName, vector<TRow>& outListRow )
        {
            vector<TRow> listRow;
            if ( readListTextRows( jsonText, sourceName, *TRow::StaticType(), &listRow, &JSONFields::appendRow<TRow> ) == false )
                return false;
            outListRow = std::move( listRow );
            return true;
        }
        /**
         * @brief 열린 이름 목록 @p listEntry(`ExtraAttributeList`, 값 칸은 `RawJSONText`)를 객체 하나의 키로 보고 새 `TDef{}` 에 읽습니다(`readProperties` 규칙).
         * @details 종류 키가 줄의 형식을 고르는 설정(온라인 제공자 항목)이 머리와 나머지를 한 번에 받은 뒤 고른 형식으로 읽는다. 값이 원문이라 글 `"1200"` 과 수 `1200` 이 갈린 채 칸에 온다.
         *          @p TEntry 는 이름 칸 `_name` 과 원문 칸 `_value` 를 가진 원소 구조체다(글만 담는 목록은 `XMLFields::readNamedValues`).
         */
        template <typename TDef, typename TEntry>
        [[nodiscard]] static PropertyReadResult<TDef> readNamedValues( const vector<TEntry>& listEntry, string_view sourceName )
        {
            vector<NamedText> listText;
            listText.reserve( listEntry.size() );
            for ( const TEntry& entry : listEntry )
            {
                listText.push_back( NamedText{ entry._name, entry._value._text } );
            }
            PropertyReadResult<TDef> result{};
            result._bValid = readNamedTexts( listText, sourceName, &result._value, *TDef::StaticType() );
            return result;
        }
        /** @brief `overlayProperties` 의 타입 지정 버전입니다. @p pfnOtherSchema 는 `readProperties` 와 같다(다른 읽기가 맡는 키). */
        template <typename TDef>
        [[nodiscard]] static bool overlayProperties( const JSONValue& object, TDef& inoutDef, string_view sourceName, XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr )
        {
            return overlayProperties( object, &inoutDef, *TDef::StaticType(), sourceName, pfnOtherSchema );
        }
        /**
         * @brief 바깥에서 받은 문서(서비스 계정 키 파일 · 스토어 응답 · glTF 확장)를 `readProperties` 규칙으로 새 `TDef{}` 에 읽되, 모르는 키는 오류로 치지 않고 @p outListIgnoredKey 에 `<sourceName>.<키>` 로 모읍니다.
         * @details 문서의 판이 올라 키가 늘어도 읽기가 깨지지 않게 한다(언리얼 `FJsonObjectConverter` 의 `CheckFlags` · 유니티 `JsonUtility` 도 모르는 키를 넘긴다).
         *          필수 · 형식 · 범위 규칙은 같다. 우리가 쓰는 설정 파일은 오타를 잡아야 하므로 `readProperties` 다.
         *          읽지 못한 값 · 범위 밖 값의 오류 글에는 키와 형식만 싣고 값은 싣지 않는다(스토어 응답의 영수증 · 토큰이 로그에 남지 않게).
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readExternal( const JSONValue& object, string_view sourceName, vector<string>& outListIgnoredKey,
                                                                    std::initializer_list<string_view> listOwnerReadKey = {} )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readKeys( object, &result._value, nullptr, *TDef::StaticType(), sourceName, listOwnerReadKey, &outListIgnoredKey );
            return result;
        }
        /** @brief 바깥 문서의 글 @p jsonText 의 뿌리 객체를 `readExternal` 규칙으로 읽습니다(`readText` 의 바깥 문서 판). 다른 판의 실행이 남긴 파일(크래시 묶음의 매니페스트)이 쓴다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readExternalText( string_view jsonText, string_view sourceName, vector<string>& outListIgnoredKey )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readTextKeys( jsonText, sourceName, &result._value, *TDef::StaticType(), &outListIgnoredKey );
            return result;
        }
        /** @brief `readListText` 와 같되 줄마다 `readExternal` 규칙으로 읽습니다. */
        template <typename TRow>
        [[nodiscard]] static bool readExternalListText( string_view jsonText, string_view sourceName, vector<TRow>& outListRow, vector<string>& outListIgnoredKey )
        {
            vector<TRow> listRow;
            if ( readListTextRows( jsonText, sourceName, *TRow::StaticType(), &listRow, &JSONFields::appendRow<TRow>, &outListIgnoredKey ) == false )
                return false;
            outListRow = std::move( listRow );
            return true;
        }
        /** @brief `readExternal` 과 같되 적지 않은 칸은 @p inoutDef 의 지금 값을 둡니다(`overlayProperties` 의 바깥 문서 판). */
        template <typename TDef>
        [[nodiscard]] static bool overlayExternal( const JSONValue& object, TDef& inoutDef, string_view sourceName, vector<string>& outListIgnoredKey,
                                                   std::initializer_list<string_view> listOwnerReadKey = {} )
        {
            return readKeys( object, &inoutDef, nullptr, *TDef::StaticType(), sourceName, listOwnerReadKey, &outListIgnoredKey );
        }

        /**
         * @brief `readProperties` 의 짝입니다 — @p pInstance 의 칸을 같은 키 규칙(`XMLFields::getAttributeName`)으로 객체 @p object 에 씁니다(`XMLFields::writeProperties` 의 JSON 짝).
         * @details 쓰는 코드가 키를 글자로 다시 적지 않는다. 필수 칸(`Required`)은 늘 쓰고, 나머지는 @p pDefaults(같은 타입의 기본 인스턴스)와 값이 다를 때만 쓴다.
         *          @p pDefaults 가 없으면 모든 칸을 쓴다(`writeEveryField`).
         *          구조체 칸은 객체로, 구조체의 `vector` · `deque` 칸은 객체 배열로, 구조체의 `map` 칸은 멤버 이름이 키인 객체로 들어가 같은 규칙으로 쓴다(원소는 모든 칸을 쓴다).
         *          빈 `optional` 칸은 키를 쓰지 않는다. 벡터 · 색 칸은 글(`"1,2,3"`)로 쓴다(직렬화기와 같다, 읽기는 글 · 배열 · 축 객체를 모두 받는다).
         *          열린 이름 목록(`ExtraAttributeList`)은 원소마다 제 이름의 키로 쓴다(값 칸이 `RawJSONText` 이면 원문, 아니면 글).
         *          비밀을 품은 칸은 쓰지 않고 `JSONFields.SecretNotWritten` 으로 알린다. @p object 가 이미 객체면 다른 키는 그대로 둔다(주인이 문서째 쓰는 키와 한 객체에 쓴다).
         */
        static void writeProperties( const JSONValue& object, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo );
        /** @brief `writeProperties` 의 타입 지정 버전입니다. 기본값은 `TDef{}` 입니다 — 새 `TDef{}` 에 읽는 쪽(`readProperties` · `readText` · `readAsset`)의 짝이다. */
        template <typename TDef>
        static void writeProperties( const JSONValue& object, const TDef& def )
        {
            const TDef defaults{};
            writeProperties( object, &def, &defaults, *TDef::StaticType() );
        }
        /** @brief 기본값과 같은 칸도 모두 씁니다(@p pDefaults 없는 `writeProperties`). 지금 값 위에 겹쳐 읽는 쪽(`overlayProperties`)은 적지 않은 칸이 형식의 기본값이 아니라 이것을 쓴다. */
        template <typename TDef>
        static void writeEveryField( const JSONValue& object, const TDef& def )
        {
            writeProperties( object, &def, nullptr, *TDef::StaticType() );
        }

    private:
        friend struct JSONFieldsTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 읽기 함수들의 몸통입니다. @p pDefaults 가 nullptr 이면 덮어쓰기입니다.
         * @details @p pOutListIgnoredKey 가 nullptr 이면 모르는 키가 오류이고(설정 파일), 아니면 그 목록에 모읍니다(바깥 문서).
         */
        [[nodiscard]] static bool readKeys( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                            std::initializer_list<string_view> listOwnerReadKey, vector<string>* pOutListIgnoredKey = nullptr,
                                            XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr );
        /** @brief 구조체 @p elementType 의 vector · deque · optional 칸을 원소마다 `readKeys` 로 읽습니다. @p fieldName 은 오류 글의 `<출처>.<키>` 입니다. */
        [[nodiscard]] static bool readStructSequence( const JSONValue& field, const TypeInfo& elementType, const ISequenceContainerWrapper& sequence, void* pContainer, string_view fieldName,
                                                      vector<string>* pOutListIgnoredKey );
        /** @brief 구조체 @p valueType 을 값으로 가진 map 칸 @p prop 을 멤버마다 읽습니다. 읽지 못한 멤버는 넣지 않고 이름과 함께 알립니다. */
        [[nodiscard]] static bool readStructMap( const JSONValue& field, const TypeInfo& valueType, const PropertyInfo& prop, void* pContainer, string_view fieldName,
                                                 vector<string>* pOutListIgnoredKey );
        /** @brief `readText` · `readAsset` 의 몸통입니다 — 문서를 파싱하고 뿌리를 새 값에 읽는다. @p pOutListIgnoredKey 는 `readKeys` 와 같다. */
        [[nodiscard]] static bool readTextKeys( string_view jsonText, string_view sourceName, void* pInstance, const TypeInfo& typeInfo, vector<string>* pOutListIgnoredKey = nullptr );
        [[nodiscard]] static bool readAssetKeys( const AssetID& assetID, void* pInstance, const TypeInfo& typeInfo );
        /** @brief `readNamedValues` 의 몸통입니다 — 이름 · JSON 원문 쌍을 객체 하나로 모아 읽는다. */
        [[nodiscard]] static bool readNamedTexts( const vector<NamedText>& listText, string_view sourceName, void* pInstance, const TypeInfo& typeInfo );
        /** @brief 목록 @p pList 끝에 새 줄을 더하고 그 주소를 돌려줍니다(`readListText` 가 형식을 지운 몸통에 넘긴다). */
        using AppendRowFunction = void* ( * )( void* pList );
        template <typename TRow>
        static void* appendRow( void* pList )
        {
            return &static_cast<vector<TRow>*>( pList )->emplace_back();
        }
        /** @brief `readListText` 의 몸통입니다. @p pOutListIgnoredKey 는 `readKeys` 와 같다. */
        [[nodiscard]] static bool readListTextRows( string_view jsonText, string_view sourceName, const TypeInfo& rowType, void* pList, AppendRowFunction pfnAppendRow,
                                                    vector<string>* pOutListIgnoredKey = nullptr );

        /**
         * @brief 객체 @p object 의 키를 리플렉션 구조체(@p pInstance, @p typeInfo)에 엄격하게 읽습니다.
         * @details 키 이름은 `XMLFields::getAttributeName` 규칙이다(`_bGenerateMips` → `generateMips`, `PROPERTY( Name = "clips" )` → `clips`).
         *          적지 않은 칸은 형식의 기본값(@p pDefaults, 타입 지정 버전은 `TDef{}`)으로 되돌린다(`XMLFields::readProperties` 와 같은 규칙).
         *          `PROPERTY( Required )` 칸이 빠지면 오류이고, 모르는 키 · 읽지 못한 값 · `Min`/`Max` 밖 값도 이름과 함께 오류다.
         *          리플렉션 구조체 칸은 객체를 받아 같은 규칙으로 들어간다. 구조체의 `vector` · `deque` 칸은 객체 배열을 받아 원소마다 같은 규칙으로 들어가고, 오류 글 · 무시 목록에 `<키>[<번호>]` 를 싣는다.
         *          구조체의 `map` 칸은 멤버 이름이 키(글 · 열거자 이름)인 객체를 받고 출처는 `<키>.<멤버>` 다. 구조체의 `optional` 칸은 객체를 받으며 null 은 값 없음이고, 덮어쓰기 읽기는 이미 있는 값 위에 얹는다. 벡터 · 색 칸(`float3` · `float4` · `quaternion`)은 글 `"1,2,3"`, 숫자 배열 `[1, 2, 3]`, 축 객체 `{"x":1,"y":2,"z":3}` 를 모두 받는다.
         *          선언하지 않은 키는 열린 이름 목록(`ExtraAttributeList`)이 있으면 그 목록이 받고(글 · 수는 그 글, 배열 · 객체는 한 줄 JSON 글, 값 칸이 `RawJSONText` 이면 모두 원문), 공용 머리(`XMLFields::isCommonHeaderName`)는 늘 받는다.
         * @return 오류가 하나도 없으면 true 입니다. 오류가 있어도 읽을 수 있는 칸은 채웁니다.
         */
        [[nodiscard]] static bool readProperties( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName );

        /**
         * @brief `readProperties` 와 같되 적지 않은 칸은 @p pInstance 의 지금 값을 그대로 둡니다.
         * @details 지금 값이 계약인 곳만 쓴다: 부모 프리셋을 물려받은 규칙, 고른 규칙 위에 얹는 에셋별 덮어쓰기. 새 값을 읽는 곳은 `readProperties` 다.
         */
        [[nodiscard]] static bool overlayProperties( const JSONValue& object, void* pInstance, const TypeInfo& typeInfo, string_view sourceName,
                                                     XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr );
    };
} // namespace sw
