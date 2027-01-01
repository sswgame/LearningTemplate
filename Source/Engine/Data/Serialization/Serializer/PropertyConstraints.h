/**
 * @file PropertyConstraints.h
 * @brief `PROPERTY` 가 선언한 제약(`Min` · `Max` · `Required`)을 읽은 값이 지키는지 봅니다. 세 형식의 읽기 끝과 설정 · 데이터 로드가 함께 씁니다.
 */
#pragma once
#include "Core/Container/unordered_set.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/IContainerWrapper.h"

namespace sw
{
    struct PropertyConstraints
    {
        /**
         * @brief 필수 칸(`PROPERTY( Required )`)이 빠졌는지 봅니다 — 적히지 않았거나, 이름 · 경로 형식(`isNameValueType`)인데 적힌 글이 비었다.
         * @details XML · JSON 의 `collectSourceErrors` 가 함께 쓰는 한 판정이다(한쪽만 바뀌면 두 포맷이 같은 데이터를 다르게 통과시킨다).
         *          빈 이름은 형식만 있고 값이 없는 칸이다 — 에디터가 빈 칸을 속성으로 적어도 데이터가 값을 준 것이 아니다.
         * @param pWrittenText 적힌 글(스칼라 칸). 적히지 않았으면 nullptr, 객체 · 목록으로 적혔으면 빈 값이 아닌 것으로 본다(@p bWritten 만 본다).
         */
        SW_API static bool isRequiredValueMissing( const PropertyInfo& prop, bool bWritten, const string_view* pWrittenText );
        /**
         * @brief 원소 하나에서 빠진 필수 칸마다 @p fnMissing( 칸 색인 ) 을 부릅니다. 필드 읽기(`XMLFields` 속성 · `JSONFields` 키)의 필수 단계이고, 형식마다 다른 것은 칸 글을 찾는 법뿐이다.
         * @param fnFindField `( 칸 색인, string& outText, bool& outbText ) -> bool`. 칸이 적혔으면 true 이고, 글 하나로 적혔으면 @p outbText 를 켜고 글을 넣는다(객체 · 목록 · 비밀은 글이 아니다).
         */
        template <typename TList, typename FnFindField, typename FnMissing>
        static void forEachMissingRequired( const TList& listProperty, FnFindField&& fnFindField, FnMissing&& fnMissing )
        {
            string text;
            bool   bText = false;
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                bText = false;
                text.clear();
                const bool        bWritten = fnFindField( propIndex, text, bText );
                const string_view textView( text );
                if ( isRequiredValueMissing( listProperty[propIndex], bWritten, bText ? &textView : nullptr ) )
                    fnMissing( propIndex );
            }
        }
        /** @brief 이름 · 경로 형식(hashed_string · TagID · FlagName · AttributeName · AssetTagName · DataPath · AssetID · CatalogKey · AssetRef<…>)인지 봅니다 — 빈 값이 "없음" 인 형식이다. 글(`string`)은 빈 값도 값이라 넣지 않는다. */
        SW_API static bool isNameValueType( const hashed_string& typeName );
        /** @brief @p prop 이 비면 안 되는 목록(`PROPERTY( NonEmpty )`)인데 @p instance 의 값이 비었는지 봅니다. 파일에 적힌 칸만 본다 — 적지 않은 칸은 `Required` 가 정한다. */
        SW_API static bool isDeclaredNonEmptyButEmpty( const PropertyInfo& prop, ObjectAddress instance );
        /** @brief 원문에 적힌 런타임 형식 이름(소유 포인터 원소의 태그 · 멤버 이름)의 형식입니다. 모르는 이름이면 nullptr 입니다. */
        [[nodiscard]] SW_API static const TypeInfo* findWrittenType( string_view typeName );

        /**
         * @brief 열쇠 글을 견줄 꼴로 만듭니다. 이름 · 경로 형식(`isNameValueType`)은 대소문자를 보지 않고, 빈 이름("None")은 빈 글(열쇠 없음)입니다. 그 밖은 적힌 글입니다.
         * @details 겹친 열쇠 검사(원문 걷기 · `XMLFields`)가 함께 쓴다. shortcut: 수 · 열거 열쇠는 적힌 글로 견줘 `1` 과 `01` 을 다르게 본다. 그렇게 적는 데이터가 생기면 값으로 읽어 견준다.
         */
        [[nodiscard]] SW_API static string makeKeyText( const hashed_string& typeName, string_view text );

        /**
         * @brief 원문 @p node 만 보고 아는 오류 — 적히지 않은 `PROPERTY( Required )` 칸과 겹친 열쇠(`PROPERTY( InheritKey )` · 맵 키) — 를 경로(`_listBone[2]._parentIndex`)로 모읍니다.
         * @details 읽은 값은 뒤 원소가 앞을 덮거나 찾기가 앞만 봐 어느 것이 틀렸는지 모른다. 구조체 칸과 목록 원소 안까지 본다. 걷기는 이 함수 하나이고 XML · JSON 은 원문 읽기 @p TSource 만 준다(한쪽만 바뀌면 두 포맷이 같은 데이터를 다르게 통과시킨다). TSource 의 정적 함수:
         *          `tryGetField( node, prop, outChild, outText, outbText )` 는 칸이 적혔으면 true 이고 글 하나로 적혔으면 @p outbText 를 켠다.
         *          `hasBody( child )` 는 안을 볼 원문이 있는지, `isObject( child )` 는 구조체 칸으로 들어갈지, `collectKeys( child, outListKey )` 는 맵 키 글을 모은다.
         *          `forEachElement( child, prop, fn )` 는 목록 원소마다 `fn( index, element, pRuntimeType )` 를 부르고, 소유 포인터 원소는 런타임 형식을 함께 준다.
         */
        template <typename TSource, typename TNode>
        static void collectSourceErrorsIn( const TNode& node, const TypeInfo& typeInfo, SourceContractErrors& outErrors, const string& prefix )
        {
            const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
            for ( const PropertyInfo& prop : typeInfo.getProperties() )
            {
                if ( prop._bIsBitField == SW_TRUE )
                    continue;
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                if ( prefix.empty() == false )
                    pathBuilder.appendFormat( "%#.", prefix );
                pathBuilder.append( prop._name.c_str() );
                const string      path  = pathBuilder.toString();
                TNode             child = {};
                string            text;
                bool              bText    = false;
                const bool        bWritten = TSource::tryGetField( node, prop, child, text, bText );
                const string_view textView( text );
                if ( isRequiredValueMissing( prop, bWritten, bText ? &textView : nullptr ) )
                {
                    outErrors._listMissing.push_back( path );
                    continue;
                }
                if ( bWritten == false || TSource::hasBody( child ) == false )
                    continue;
                const bool bContainer = prop._bIsContainer == SW_TRUE;
                const bool bWrapped   = bContainer && prop._container._pWrapper != nullptr;
                if ( bWrapped && prop._container._pWrapper->asMap() != nullptr )
                {
                    vector<string> listKey;
                    TSource::collectKeys( child, listKey );
                    if ( isRequiredEnumTable( prop ) )
                        collectMissingEnumKeys( prop, vector<string_view>( listKey.begin(), listKey.end() ), path, outErrors._listMissing );
                    // 맵은 뒤 항목이 앞 값을 덮는다.
                    unordered_set<string> uniqueMapKey;
                    for ( const string& key : listKey )
                    {
                        collectRepeatedKey( prop._container._keyTypeName, key, path, uniqueMapKey, outErrors._listRepeatedKey );
                    }
                }
                const TypeInfo* pNested = ValueSerializer::findNestedObjectType( bContainer ? prop._container._elementTypeName : prop._typeName, bContainer ? prop.findElementBinding() : prop.findValueBinding(), context );
                // optional 은 원소 목록이 아니라 값 하나다 — 적힌 몸통이 곧 그 구조체다.
                const ISequenceContainerWrapper* const pSequence = bContainer ? prop.findFlatSequence() : nullptr;
                const bool                             bOptional = pSequence != nullptr && pSequence->isOptional();
                if ( bContainer == false || bOptional )
                {
                    if ( pNested != nullptr && TSource::isObject( child ) )
                        collectSourceErrorsIn<TSource>( child, *pNested, outErrors, path );
                    continue;
                }
                const PropertyInfo* const pKeyProp = pSequence != nullptr && pNested != nullptr ? PropertySerializer::findListKey( *pNested ) : nullptr;
                unordered_set<string>     uniqueKey;
                TSource::forEachElement( child, prop, [&]( const size_t elementIndex, const TNode& element, const TypeInfo* pRuntimeType )
                {
                    const TypeInfo* pItem = pRuntimeType != nullptr ? pRuntimeType : pNested;
                    if ( pItem == nullptr )
                        return;
                    StringBuilder<constant::buffer::kMax256> elementPath;
                    elementPath.appendFormat( "%#[%#]", path, static_cast<uint64>( elementIndex ) );
                    if ( pRuntimeType != nullptr )
                        elementPath.appendFormat( "(%#)", pRuntimeType->_name.c_str() ); // 어느 컴포넌트인지 경로에 남긴다
                    if ( pKeyProp != nullptr )
                    {
                        TNode  keyNode = {};
                        string keyText;
                        bool   bKeyText = false;
                        if ( TSource::tryGetField( element, *pKeyProp, keyNode, keyText, bKeyText ) && bKeyText )
                        {
                            StringBuilder<constant::buffer::kMax256> keyPath;
                            keyPath.appendFormat( "%#.%#", elementPath.view(), pKeyProp->_name.c_str() );
                            collectRepeatedKey( pKeyProp->_typeName, keyText, keyPath.toString(), uniqueKey, outErrors._listRepeatedKey );
                        }
                    }
                    collectSourceErrorsIn<TSource>( element, *pItem, outErrors, elementPath.toString() );
                } );
            }
        }

        /**
         * @brief `Min`/`Max` 밖 숫자 칸마다 "경로 = 값 is outside [아래, 위]" 한 줄을 모읍니다(로드 시점 계약 검사 — 설정 JSON 과 데이터 XML 이 함께 씁니다).
         * @details 구조체 칸과 시퀀스(vector, 고정 배열) 원소는 늘 들어가 본다(구조체 원소는 그 칸, 숫자 원소는 그 프로퍼티의 범위). 비트필드 · 접근자 칸은 보지 않는다.
         *          맵과 중첩 컨테이너는 원소 경로를 하나로 정할 수 없어 보지 않는다.
         *          범위를 어디까지 보는지 부르는 쪽이 고르지 않는다. 고르게 하면 읽기 경로마다 계약이 달라진다(설정 JSON · 데이터 XML · 세이브가 같은 `Min` · `Max` 를 다르게 지켰다).
         *          경계는 인스펙터와 같은 함수로 푼다(`PropertyInfo::computeAllowedRange`) — 숫자 경계와 필드 경계(`Min = "-_halfSize"`)를 함께 지킨다.
         *          @p instance 는 @p typeInfo 객체의 주소다(필드 경계를 이 객체에서 읽는다).
         */
        SW_API static void collectRangeErrors( const TypeInfo& typeInfo, ObjectAddress instance, const string& prefix, vector<string>& outListError,
                                               const vector<RestoredPropertyValue>* pListRestored = nullptr );
        /**
         * @brief `collectRangeErrors` 의 칸 하나입니다. @p instance 는 @p prop 을 가진 객체의 주소입니다.
         * @details 파일에 적힌 칸만 보는 읽기(`XMLFields::readProperties`)가 부른다 — 적지 않은 칸은 코드의 초기값이라 데이터 오류가 아니다.
         */
        SW_API static void collectPropertyRangeErrors( const PropertyInfo& prop, ObjectAddress instance, const string& prefix, vector<string>& outListError,
                                                       const vector<RestoredPropertyValue>* pListRestored = nullptr );
        /**
         * @brief 읽기를 끝낸 인스턴스가 `Min` · `Max` 를 지키는지 봅니다. 어기면 칸마다 오류 로그를 남기고 false 입니다.
         * @details 세 포맷(바이너리 · JSON · XML)의 읽기 공통 끝이 부릅니다 — 호출부마다 따로 부르면 부르지 않는 경로의 값이 범위 밖인 채 성공으로 돌아온다.
         *          위반이 없으면 글을 만들지 않고 첫 위반에서 멈추는 빠른 길로 끝납니다.
         */
        [[nodiscard]] SW_API static bool isWithinDeclaredRanges( const TypeInfo& typeInfo, ObjectAddress instance );
        /**
         * @brief 로그 없이 범위만 봅니다. 남이 보낸 상태 바이트(롤백 · 넷 · 세이브)의 읽기용. 거절은 읽기 실패로만 알린다(손 `io.check` 와 같은 계약, 깨진 바이트로 오류 로그를 쏟게 하지 않는다).
         */
        [[nodiscard]] SW_API static bool isEveryValueWithinDeclaredRange( const TypeInfo& typeInfo, ObjectAddress instance );

        /**
         * @brief 세 포맷의 소프트 읽기 공통 끝입니다 — 선언한 범위와 읽기 검사를 보고, 어긴 것을 모두 오류 로그로 남깁니다.
         * @details 소프트 읽기가 되돌린 칸(@p listRestored)의 범위는 보지 않는다. 읽기 검사의 까닭을 남기지 않으면 중첩 구조체의 거절이 부모에서 "읽을 수 없는 값" 으로만 보인다.
         */
        [[nodiscard]] SW_API static bool isReadAccepted( const TypeInfo& typeInfo, ObjectAddress instance, const vector<RestoredPropertyValue>& listRestored );
        /** @brief 로그 없이 범위와 읽기 검사를 봅니다. 남이 보낸 상태 바이트(롤백 · 넷 · 세이브)의 읽기용입니다(`isEveryValueWithinDeclaredRange` 의 짝). */
        [[nodiscard]] SW_API static bool isEveryReadValueAccepted( const TypeInfo& typeInfo, ObjectAddress instance );

    private:
        /** @brief @p prop 이 열거자마다 키가 하나씩 고정된 맵(`EnumArray<E, T>`)이고 `Required` 이면 true 입니다(`collectMissingEnumKeys` 가 볼 칸). */
        SW_API static bool isRequiredEnumTable( const PropertyInfo& prop );
        /**
         * @brief 필수 열거자 표(`PROPERTY( Required ) EnumArray<E, T>`)에서 원문에 키가 없는 열거자마다 `경로[열거자]` 를 @p outListPath 에 더합니다.
         * @details 판정은 읽은 값이 아니라 원문이 그 키를 적었는지다. 키를 적고 값을 비우면 명시적 "없음"이고, 키가 빠진 것만 오류다
         *          (hashed_string 이 "None" 을 빈 이름으로 읽어도 둘이 갈린다). XML · JSON 의 `collectSourceErrors` 가 원문의 키 글을 모아 부른다.
         *          키 글은 쓰기가 내는 열거자 이름과 견준다. 바이너리 · 레이아웃 형식은 칸 수가 고정이라 키가 빠질 수 없다.
         * @param listWrittenKey 원문에 적힌 키 글(순서 무관)
         */
        SW_API static void collectMissingEnumKeys( const PropertyInfo& prop, const vector<string_view>& listWrittenKey, const string& path, vector<string>& outListPath );
        /** @brief 열쇠 글 @p text(형식 @p typeName)가 @p inoutUniqueKey 에 이미 있으면 `경로="글"` 을 @p outListRepeated 에 더합니다. 빈 열쇠는 견주지 않습니다. */
        SW_API static void collectRepeatedKey( const hashed_string& typeName, string_view text, string_view path, unordered_set<string>& inoutUniqueKey, vector<string>& outListRepeated );
    };
} // namespace sw
