/**
 * @file TagContainer.h
 * @brief 태그 집합 · 질의 API 입니다(`TagID` 자체는 `Core/String/Name/TagID.h`).
 *
 * @details 여기 남은 것은 리플렉션이 필요한 것들입니다. `PROPERTY` 로 직렬화되는 태그 집합
 *          (`TagContainer`)과 질의(`TagQuery`)입니다. `TagID` 는 Core 기능만 쓰는 값 타입이라
 *          `Core/String/Name/TagID.h` 로 내렸습니다(이유는 그 파일의 @note 참고).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) TagContainer: GameObject 에 붙는 태그 집합
    // ------------------------------------------------------------------------------
    REFLECT()
    class SW_API TagContainer
    {
    public:
        REFLECT_BODY();
        /** @brief 빈 컨테이너로 만듭니다. */
        TagContainer() = default;
        /** @brief 초기 태그 목록으로 만듭니다. 잘못된 태그는 `addTag` 처럼 버립니다. */
        TagContainer( std::initializer_list<TagID> tags );

        /**
         * @brief 목록의 불변식(정렬 · 유일 · 유효한 태그만)을 다시 세우고 버린 잘못된 태그 수를 돌려줍니다.
         * @details 찾기 · 넣기 · 빼기가 이분 탐색이라 불변식이 깨지면 조용히 틀린다. 직렬화기는 PROPERTY 목록을 불변식을 모른 채 채우므로
         *          세 형식의 읽기 끝이 이 형식의 읽은 뒤 처리기(TagContainer.cpp 의 `SW_SERIALIZE_POST_READ`)로 부른다. 인스펙터가 칸을 바로 고친 쪽은 칸의 주인이 부른다.
         */
        uint32 normalize();
        /**
         * @brief `normalize` 하고, 버린 잘못된 태그가 있으면 오류 한 줄(`TagContainer.InvalidTagDropped`)을 남깁니다.
         * @details 데이터 읽기 끝과 인스펙터 편집이 같은 판정이라 로그 id 를 하나로 둔다. @p pOwnerName 은 로그에 붙일 목록의 주인입니다.
         */
        void normalizeAndReport( const utf8* pOwnerName );

        /** @brief 용량을 예약합니다. */
        void reserve( uint32 capacity ) { _listTag.reserve( capacity ); }

        /** @brief 태그를 추가합니다. */
        void addTag( TagID tag );

        /** @brief 태그를 제거합니다. */
        void removeTag( TagID tag );

        /** @brief 태그를 포함하는지 반환합니다. @p match 가 `Exact` 면 같은 ID 만, `Hierarchy` 면 하위 태그도 인정합니다. */
        bool hasTag( TagID tag, TagMatch match = TagMatch::Hierarchy ) const;

        /** @brief required 의 태그를 모두 포함하는지 검사합니다. */
        bool hasAllTags( const TagContainer& required ) const;

        /** @brief other 의 태그 중 하나라도 포함하는지 검사합니다. */
        bool hasAnyTag( const TagContainer& other ) const;

        /** @brief @p tag 가 이 집합의 태그 하나와 같거나 그 하위면 true 입니다(트리거 태그 맞추기, 언리얼 `FGameplayTag::MatchesAny`). `hasTag` 는 반대로 집합 쪽이 하위인지 본다. */
        bool hasTagOrAncestor( TagID tag ) const;

        /** @brief required 는 모두 포함하고 forbidden 은 하나도 없는지 검사합니다. */
        bool matchesTags( const TagContainer& required, const TagContainer& forbidden ) const;

        /** @brief 태그 개수를 반환합니다. */
        uint32 getTagCount() const { return static_cast<uint32>( _listTag.size() ); }

        /** @brief 태그를 모두 지웁니다. */
        void clear() { _listTag.clear(); }

        /** @brief 태그 목록을 반환합니다. */
        const vector<TagID>& getTags() const { return _listTag; }

    private:
        PROPERTY()
        vector<TagID> _listTag{};
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) TagQuery · TagQueryExpr: 불리언 식 트리로 만드는 복합 질의
    // ------------------------------------------------------------------------------
    enum class TagQueryExprType : uint8
    {
        Undefined = 0,
        AnyTagsMatch,
        AllTagsMatch,
        NoTagsMatch,
        AnyExprMatch, // 논리합(OR)
        AllExprMatch, // 논리곱(AND)
        NotExprMatch  // 논리 부정(NOT)
    };

    struct TagQueryExpr
    {
        TagQueryExprType     _type{ TagQueryExprType::Undefined };
        TagContainer         _tags{};
        vector<TagQueryExpr> _listSubExpr{};

        static TagQueryExpr createAnyTagsMatch( const TagContainer& tags )
        {
            TagQueryExpr expr;
            expr._type = TagQueryExprType::AnyTagsMatch;
            expr._tags = tags;
            return expr;
        }

        static TagQueryExpr createAllTagsMatch( const TagContainer& tags )
        {
            TagQueryExpr expr;
            expr._type = TagQueryExprType::AllTagsMatch;
            expr._tags = tags;
            return expr;
        }

        static TagQueryExpr createNoTagsMatch( const TagContainer& tags )
        {
            TagQueryExpr expr;
            expr._type = TagQueryExprType::NoTagsMatch;
            expr._tags = tags;
            return expr;
        }

        static TagQueryExpr createAllExprMatch( vector<TagQueryExpr> listSubExpr )
        {
            TagQueryExpr expr;
            expr._type        = TagQueryExprType::AllExprMatch;
            expr._listSubExpr = std::move( listSubExpr );
            return expr;
        }

        static TagQueryExpr createAnyExprMatch( vector<TagQueryExpr> listSubExpr )
        {
            TagQueryExpr expr;
            expr._type        = TagQueryExprType::AnyExprMatch;
            expr._listSubExpr = std::move( listSubExpr );
            return expr;
        }

        static TagQueryExpr createNotExprMatch( TagQueryExpr subExpr )
        {
            TagQueryExpr expr;
            expr._type = TagQueryExprType::NotExprMatch;
            expr._listSubExpr.push_back( std::move( subExpr ) );
            return expr;
        }
    };
} // namespace sw

namespace sw
{
    class SW_API TagQuery
    {
    public:
        TagQuery() = default;

        static TagQuery createAnyMatch( const TagContainer& tags );
        static TagQuery createAllMatch( const TagContainer& tags );
        static TagQuery createNoMatch( const TagContainer& tags );
        static TagQuery createExpression( const TagQueryExpr& expr );

        bool matches( const TagContainer& container ) const;
        bool isEmpty() const { return _rootExpr._type == TagQueryExprType::Undefined; }
        void clear() { _rootExpr = TagQueryExpr{}; }

        const TagQueryExpr& getRootExpr() const { return _rootExpr; }

    private:
        static bool evaluateExpr( const TagQueryExpr& expr, const TagContainer& container );

    private:
        TagQueryExpr _rootExpr{};
    };
} // namespace sw
