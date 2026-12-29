/**
 * @file PropertyConstraints.h
 * @brief `PROPERTY` 가 선언한 제약(`Min` · `Max` · `Required`)을 읽은 값이 지키는지 봅니다. 세 형식의 읽기 끝과 설정 · 데이터 로드가 함께 씁니다.
 */
#pragma once
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/IContainerWrapper.h"

namespace sw
{
    /** @brief 필수 판정의 범위입니다 — 원소가 부모를 가리키면(`PROPERTY( InheritParent )` 칸이 적힘) `RequiredAtRoot` 칸은 물려받은 값이다. */
    ENUM()
    enum class RequiredScope : uint8
    {
        Root,      ///< 부모가 없다 — `Required` 와 `RequiredAtRoot` 칸이 모두 필수다.
        Inherited, ///< 부모를 가리킨다 — `Required` 칸만 필수다.
    };

    struct PropertyConstraints
    {
        /**
         * @brief 필수 칸(`PROPERTY( Required )`)이 빠졌는지 봅니다 — 적히지 않았거나, 이름 · 경로 형식(`isNameValueType`)인데 적힌 글이 비었다.
         * @details XML · JSON 의 `collectMissingRequired` 가 함께 쓰는 한 판정이다(한쪽만 바뀌면 두 포맷이 같은 데이터를 다르게 통과시킨다).
         *          빈 이름은 형식만 있고 값이 없는 칸이다 — 에디터가 빈 칸을 속성으로 적어도 데이터가 값을 준 것이 아니다.
         * @param pWrittenText 적힌 글(스칼라 칸). 적히지 않았으면 nullptr, 객체 · 목록으로 적혔으면 빈 값이 아닌 것으로 본다(@p bWritten 만 본다).
         * @param scope 원소가 부모를 가리키는지(`forEachMissingRequired` 가 정한다). 부모를 모르는 읽기(객체 · 인스턴스 구조체)는 `Root` 다.
         */
        SW_API static bool isRequiredValueMissing( const PropertyInfo& prop, bool bWritten, const string_view* pWrittenText, RequiredScope scope );
        /**
         * @brief 원소 하나에서 빠진 필수 칸마다 @p missingFunction( 칸 색인 ) 을 부릅니다. 필드 읽기(`XMLFields` 속성 · `JSONFields` 키)의 필수 단계이고, 형식마다 다른 것은 칸 글을 찾는 법뿐이다.
         * @details 판정 범위는 `InheritParent` 칸이 비어 있지 않게 적혔으면 `Inherited`, 아니면 `Root` 다(부모를 가리키는 원소는 `RequiredAtRoot` 칸을 물려받는다).
         * @param findFieldFunction `( 칸 색인, string& outText, bool& bOutText ) -> bool`. 칸이 적혔으면 true 이고, 글 하나로 적혔으면 @p bOutText 를 켜고 글을 넣는다(객체 · 목록 · 비밀은 글이 아니다).
         */
        template <typename TList, typename FnFindField, typename FnMissing>
        static void forEachMissingRequired( const TList& listProperty, FnFindField&& findFieldFunction, FnMissing&& missingFunction )
        {
            RequiredScope scope = RequiredScope::Root;
            string        text;
            bool          bText = false;
            for ( size_t propIndex = 0; propIndex < listProperty.size() && scope == RequiredScope::Root; ++propIndex )
            {
                if ( listProperty[propIndex]._metadata->hasFlag( PropertyMetadataFlag::InheritParent ) == false )
                    continue;
                bText = false;
                text.clear();
                const bool bWritten = findFieldFunction( propIndex, text, bText );
                if ( bWritten && text.empty() == false )
                    scope = RequiredScope::Inherited;
            }
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                bText = false;
                text.clear();
                const bool        bWritten = findFieldFunction( propIndex, text, bText );
                const string_view textView( text );
                if ( isRequiredValueMissing( listProperty[propIndex], bWritten, bText ? &textView : nullptr, scope ) )
                    missingFunction( propIndex );
            }
        }
        /** @brief 이름 · 경로 형식(hashed_string · TagID · FlagName · AttributeName · AssetTagName · DataPath · AssetID · CatalogKey · AssetRef<…>)인지 봅니다 — 빈 값이 "없음" 인 형식이다. 글(`string`)은 빈 값도 값이라 넣지 않는다. */
        SW_API static bool isNameValueType( const hashed_string& typeName );
        /** @brief @p prop 이 비면 안 되는 목록(`PROPERTY( NonEmpty )`)인데 @p instance 의 값이 비었는지 봅니다. 파일에 적힌 칸만 본다 — 적지 않은 칸은 `Required` 가 정한다. */
        SW_API static bool isDeclaredNonEmptyButEmpty( const PropertyInfo& prop, ObjectAddress instance );
        /** @brief @p prop 이 열거자마다 키가 하나씩 고정된 맵(`EnumArray<E, T>`)이고 `Required` 이면 true 입니다(`collectMissingEnumKeys` 가 볼 칸). */
        SW_API static bool isRequiredEnumTable( const PropertyInfo& prop );
        /**
         * @brief 필수 열거자 표(`PROPERTY( Required ) EnumArray<E, T>`)에서 원문에 키가 없는 열거자마다 `경로[열거자]` 를 @p outListPath 에 더합니다.
         * @details 판정은 읽은 값이 아니라 원문이 그 키를 적었는지다. 키를 적고 값을 비우면 명시적 "없음"이고, 키가 빠진 것만 오류다
         *          (hashed_string 이 "None" 을 빈 이름으로 읽어도 둘이 갈린다). XML · JSON 의 `collectMissingRequired` 가 원문의 키 글을 모아 부른다.
         *          키 글은 쓰기가 내는 열거자 이름과 견준다. 바이너리 · 레이아웃 형식은 칸 수가 고정이라 키가 빠질 수 없다.
         * @param listWrittenKey 원문에 적힌 키 글(순서 무관)
         */
        SW_API static void collectMissingEnumKeys( const PropertyInfo& prop, const vector<string_view>& listWrittenKey, const string& path, vector<string>& outListPath );
        /** @brief 원문에 적힌 런타임 형식 이름(소유 포인터 원소의 태그 · 멤버 이름)의 형식입니다. 모르는 이름이면 nullptr 입니다. */
        [[nodiscard]] SW_API static const TypeInfo* findWrittenType( string_view typeName );

        /**
         * @brief `PROPERTY( Required )` 칸 가운데 원문 @p node 에 적히지 않은 것을 경로(`_listBone[2]._parentIndex`)로 모읍니다. 구조체 칸과 목록 원소 안까지 본다.
         * @details 걷기는 이 함수 하나이고 XML · JSON 은 원문 읽기 @p TSource 만 준다(한쪽만 바뀌면 두 포맷이 같은 데이터를 다르게 통과시킨다). TSource 의 정적 함수:
         *          `tryGetField( node, prop, outChild, outText, bOutText )` 는 칸이 적혔으면 true 이고 글 하나로 적혔으면 @p bOutText 를 켠다.
         *          `hasBody( child )` 는 안을 볼 원문이 있는지, `isObject( child )` 는 구조체 칸으로 들어갈지, `collectKeys( child, outListKey )` 는 맵 키 글을 모은다.
         *          `forEachElement( child, prop, fn )` 는 목록 원소마다 `fn( index, element, pRuntimeType )` 를 부르고, 소유 포인터 원소는 런타임 형식을 함께 준다.
         */
        template <typename TSource, typename TNode>
        static void collectMissingRequiredIn( const TNode& node, const TypeInfo& typeInfo, vector<string>& outListPath, const string& prefix )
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
                if ( isRequiredValueMissing( prop, bWritten, bText ? &textView : nullptr, RequiredScope::Root ) )
                {
                    outListPath.push_back( path );
                    continue;
                }
                if ( bWritten == false || TSource::hasBody( child ) == false )
                    continue;
                if ( isRequiredEnumTable( prop ) )
                {
                    vector<string> listKey;
                    TSource::collectKeys( child, listKey );
                    collectMissingEnumKeys( prop, vector<string_view>( listKey.begin(), listKey.end() ), path, outListPath );
                }
                const bool      bContainer = prop._bIsContainer == SW_TRUE;
                const TypeInfo* pNested    = ValueSerializer::findNestedObjectType( bContainer ? prop._container._elementTypeName : prop._typeName, bContainer ? prop.findElementBinding() : prop.findValueBinding(), context );
                // optional 은 원소 목록이 아니라 값 하나다 — 적힌 몸통이 곧 그 구조체다.
                const ISequenceContainerWrapper* const pSequence = bContainer ? prop.findFlatSequence() : nullptr;
                const bool                             bOptional = pSequence != nullptr && pSequence->isOptional();
                if ( bContainer == false || bOptional )
                {
                    if ( pNested != nullptr && TSource::isObject( child ) )
                        collectMissingRequiredIn<TSource>( child, *pNested, outListPath, path );
                    continue;
                }
                TSource::forEachElement( child, prop, [&]( const size_t elementIndex, const TNode& element, const TypeInfo* pRuntimeType )
                {
                    const TypeInfo* pItem = pRuntimeType != nullptr ? pRuntimeType : pNested;
                    if ( pItem == nullptr )
                        return;
                    StringBuilder<constant::buffer::kMax256> elementPath;
                    elementPath.appendFormat( "%#[%#]", path, static_cast<uint64>( elementIndex ) );
                    if ( pRuntimeType != nullptr )
                        elementPath.appendFormat( "(%#)", pRuntimeType->_name.c_str() ); // 어느 컴포넌트인지 경로에 남긴다
                    collectMissingRequiredIn<TSource>( element, *pItem, outListPath, elementPath.toString() );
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
         * @details 세 포맷(바이너리 · JSON · XML)의 읽기 공통 끝이 부릅니다 — 호출부마다 따로 부르면 부르지 않는 경로의 값이 범위 밖인 채 성공으로 돌아온다(A-19).
         *          위반이 없으면 글을 만들지 않고 첫 위반에서 멈추는 빠른 길로 끝납니다.
         */
        [[nodiscard]] SW_API static bool isWithinDeclaredRanges( const TypeInfo& typeInfo, ObjectAddress instance );
        /**
         * @brief 로그 없이 범위만 봅니다. 남이 보낸 상태 바이트(롤백 · 넷 · 세이브)의 읽기용. 거절은 읽기 실패로만 알린다(손 `io.check` 와 같은 계약, 깨진 바이트로 오류 로그를 쏟게 하지 않는다).
         */
        [[nodiscard]] SW_API static bool isEveryValueWithinDeclaredRange( const TypeInfo& typeInfo, ObjectAddress instance );
        /**
         * @brief 위와 같되 소프트 읽기가 읽기 전 값으로 되돌린 칸(@p listRestored — 어느 깊이든)은 보지 않습니다. 세 형식(JSON · XML · 바이너리)의 소프트 읽기 끝이 모두 이것을 지난다.
         * @details 되돌린 칸은 파일 값이 아니라 읽기 전 값이고(바탕 층 형식의 새 객체면 0 — 범위 밖), 그 칸의 잘못은 orphan 이 이미 알렸다.
         *          보면 모르는 키 · 읽지 못한 값 하나가 범위 밖 오류 묶음으로 덧나 알려진다. 목록은 `ObjectReadSession::getRestoredValues` 가 준다.
         */
        [[nodiscard]] SW_API static bool isWithinDeclaredRanges( const TypeInfo& typeInfo, ObjectAddress instance, const vector<RestoredPropertyValue>& listRestored );

        /**
         * @brief 읽기 공통 끝입니다 — 선언된 범위(`isWithinDeclaredRanges`)와 읽기 검사(`REFLECT( ReadValidate )`, 값으로 든 구조체까지)를 함께 봅니다.
         * @details 세 포맷(바이너리 · JSON · XML)의 읽기 끝과 상태 바이트 읽기(`StateIO::reflected`)가 이것만 부른다 — 읽기 검사를 부르는 쪽(세이브 · 레코드 읽기)이
         *          손으로 따로 부르면 부르지 않는 길이 생긴다(스키마 결합형 읽기는 `LayoutSerializer::readObject` 가 같은 검사를 부른다).
         *          범위 위반은 칸마다 오류 로그를 남기고, 읽기 검사의 거절은 로그 없이 실패로만 알린다(받은 바이트의 거절 — 손 `io.check` 와 같은 계약).
         */
        [[nodiscard]] SW_API static bool isReadAccepted( const TypeInfo& typeInfo, ObjectAddress instance );
        /** @brief 위와 같되 소프트 읽기가 되돌린 칸(@p listRestored)의 범위는 보지 않습니다(`isWithinDeclaredRanges` 의 되돌린 칸 판). */
        [[nodiscard]] SW_API static bool isReadAccepted( const TypeInfo& typeInfo, ObjectAddress instance, const vector<RestoredPropertyValue>& listRestored );
        /** @brief 로그 없이 범위와 읽기 검사를 봅니다. 남이 보낸 상태 바이트(롤백 · 넷 · 세이브)의 읽기용입니다(`isEveryValueWithinDeclaredRange` 의 짝). */
        [[nodiscard]] SW_API static bool isEveryReadValueAccepted( const TypeInfo& typeInfo, ObjectAddress instance );
    };
} // namespace sw
