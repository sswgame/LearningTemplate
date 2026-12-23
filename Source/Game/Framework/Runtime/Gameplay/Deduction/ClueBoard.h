/**
 * @file ClueBoard.h
 * @brief 추리 게임이 함께 쓰는 단서 보드(법정 기록)입니다: 가진 단서와 내용 개정, 단서 연결, 결론 판정, 순서 있는 조사.
 * @details 공포 키트의 추리(연결 + 답), 몬스터 헌트의 조사(순서), 대화 러너의 증언 추궁(가진 증거 제시)이 이 하나를 씁니다.
 *          벌칙(정신력 · 신뢰 게이지)은 결과를 받은 쪽이 깎습니다. 역전재판의 법정 기록처럼 같은 증거를 다시 얻으면 개정 번호가 올라갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 가진 단서 하나입니다. `_revision` 은 내용이 갱신된 횟수입니다(0 이 처음 내용). */
    REFLECT()
    struct SW_GAME_API ClueEntry
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _revision{ 0 };
    };

    /** @brief 단서 보드의 연결 하나입니다. 순서는 상관없습니다(`isSame`). */
    REFLECT()
    struct SW_GAME_API ClueLink
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _first{};
        PROPERTY()
        hashed_string _second{};

        bool isSame( const hashed_string& first, const hashed_string& second ) const
        {
            return ( _first == first && _second == second ) || ( _first == second && _second == first );
        }
    };

    /** @brief 결론 하나를 낸 판정입니다. */
    ENUM()
    enum class ClueAnswerResult : uint8
    {
        Correct = 0,
        MissingClue, ///< 꼭 필요한 단서를 가지고 있지 않다(벌칙 없음)
        Wrong        ///< 답이 틀렸거나 필요한 연결이 없다
    };
} // namespace sw

namespace sw
{
    /** @brief 가진 단서와 연결입니다. */
    REFLECT()
    class SW_GAME_API ClueBoard
    {
    public:
        REFLECT_BODY();

        /** @brief 단서를 더합니다. 새로 얻었거나 개정 번호가 올라가면 true 입니다. 빈 id 는 false 입니다. */
        bool addClue( const hashed_string& clueID, int32 revision = 0 );
        bool hasClue( const hashed_string& clueID ) const { return findClue( clueID ) != nullptr; }
        /** @brief 가진 단서의 개정 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findRevision( const hashed_string& clueID ) const;
        const vector<ClueEntry>&      getClues() const { return _listClue; }

        /** @brief 두 단서를 잇습니다. 가지지 않았거나 같은 단서이거나 이미 이었으면 false 입니다. */
        [[nodiscard]] bool      link( const hashed_string& first, const hashed_string& second );
        bool                    unlink( const hashed_string& first, const hashed_string& second );
        bool                    isLinked( const hashed_string& first, const hashed_string& second ) const;
        void                    clearLinks() { _listLink.clear(); }
        const vector<ClueLink>& getLinks() const { return _listLink; }
        /** @brief 단서와 연결을 모두 지웁니다. */
        void clear();

        /** @brief 결론을 냅니다. @p listRequired 의 단서를 모두 가지고 모두 이었고 @p answer 가 @p expected 이면 `Correct` 입니다. 상태는 바꾸지 않습니다. */
        ClueAnswerResult evaluate( const vector<ClueLink>& listRequired, const hashed_string& expected, const hashed_string& answer ) const;

        /** @brief 순서 있는 조사에서 지금 열린 순서(아직 안 가진 단서 중 가장 작은 `_order`)입니다. 다 가졌으면 비어 있습니다. @p listClue 의 원소는 `_id` · `_order` 를 가집니다. */
        template <typename TClue>
        [[nodiscard]] optional<int32> findOpenOrder( const vector<TClue>& listClue ) const
        {
            optional<int32> openOrder;
            for ( const TClue& clue : listClue )
            {
                const bool bEarlier = openOrder.has_value() == false || clue._order < *openOrder;
                if ( bEarlier && hasClue( clue._id ) == false )
                    openOrder = clue._order;
            }
            return openOrder;
        }

        /** @brief 읽은 상태가 보드의 규칙을 지키는지 봅니다(빈 id · 겹친 단서 없음, 연결은 가진 서로 다른 단서끼리 한 번). */
        [[nodiscard]] bool isConsistent() const;

        /** @brief "a-b,c-d" 글을 연결 목록으로 읽습니다. 틀린 모양(자기 자신과의 연결 포함)이 있으면 false 이고 @p outBadToken 이 그 글입니다. */
        [[nodiscard]] static bool parseLinks( string_view text, vector<ClueLink>& outListLink, string_view& outBadToken );

    private:
        const ClueEntry* findClue( const hashed_string& clueID ) const;

    private:
        PROPERTY( RuntimeState )
        vector<ClueEntry> _listClue{};
        PROPERTY( RuntimeState )
        vector<ClueLink> _listLink{};
    };
} // namespace sw
