/**
 * @file BeastHuntBoard.h
 * @brief 수렵 캠프의 말판 놀이 — 작은 격자에서 기계 말을 움직여 점수를 겨룹니다(호라이즌 Forbidden West 의 Machine Strike 를 줄인 것). 엔진 시계 · 렌더를 모릅니다.
 * @details 차례마다 `_movesPerTurn` 개의 말을 하나씩 움직입니다. 말은 `_move` 칸(맨해튼 거리) 안의 빈 칸으로 가고, `_range` 안의 상대 말 하나(체력이 가장 낮은 것)를 칩니다.
 *          피해는 `공격 + 선 칸의 지형 - 상대 칸의 지형`(최소 1)이고 지형은 `^` 높은 곳 +1, `~` 늪 -1 입니다. 말을 부수면 그 말의 `_points` 를 얻고,
 *          `_victory` 점을 먼저 모으거나 상대 말을 다 부수면 이깁니다. 상대(괴물 쪽)는 가장 값이 큰 수를 고릅니다.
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
    /** @brief 말의 편입니다. */
    ENUM()
    enum class BeastHuntBoardSide : uint8
    {
        Hunter = 0, ///< 플레이어
        Beast,
    };

    /** @brief 판의 결과입니다(플레이어 기준). */
    ENUM()
    enum class BeastHuntBoardResult : uint8
    {
        Playing = 0,
        Won,
        Lost,
    };

    /** @brief 말 종류 하나입니다(`<Piece/>`). */
    REFLECT()
    struct BeastHuntPieceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0 )
        int32 _attack{ 2 };
        PROPERTY( Min = 1 )
        int32 _health{ 4 };
        PROPERTY( Min = 1 )
        int32 _move{ 2 };
        PROPERTY( Min = 1 )
        int32 _range{ 1 };
        PROPERTY( Min = 0 )
        int32 _points{ 1 };
    };

    /** @brief 처음 놓인 말 하나입니다(`<Place piece x y side/>`). */
    REFLECT()
    struct BeastHuntPlacementDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _piece{};
        PROPERTY( Required, Min = 0 )
        int32 _x{ 0 };
        PROPERTY( Required, Min = 0 )
        int32 _y{ 0 };
        PROPERTY( Required )
        BeastHuntBoardSide _side{ BeastHuntBoardSide::Hunter };
    };

    /** @brief 말판 하나입니다(`<Board>`). `_size` 가 0 이면 말판이 없습니다. */
    REFLECT()
    struct SW_KIT_API BeastHuntBoardDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 3, Max = 8 )
        int32 _size{ 0 };
        PROPERTY( Min = 1 )
        int32 _victory{ 3 };
        PROPERTY( Min = 1 )
        int32 _movesPerTurn{ 2 };
        PROPERTY()
        string _terrain{}; ///< 아래 줄부터 `/` 로 나눈 줄마다 `.` · `^` · `~`

        PROPERTY( RepeatedElement, Name = "Piece" )
        vector<BeastHuntPieceDef> _listPiece{};
        PROPERTY( RepeatedElement, Name = "Place" )
        vector<BeastHuntPlacementDef> _listPlacement{};

        /** @brief 지형 글 · 말 배치가 판과 맞는지 봅니다. 틀리면 그 이유를 돌려주고, 맞으면 빈 글입니다. */
        const utf8*              findProblem() const;
        const BeastHuntPieceDef* findPiece( const hashed_string& id ) const;
        /** @brief 칸 (@p x, @p y) 의 지형 값(+1 · 0 · -1)입니다. */
        int32 findTerrain( int32 x, int32 y ) const;
    };

    /** @brief 말 하나의 상태입니다. 종류는 같은 번호의 배치(`_listPlacement`)가 정합니다. */
    REFLECT()
    struct BeastHuntBoardPiece
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _x{ 0 };
        PROPERTY( RuntimeState )
        int32 _y{ 0 };
        PROPERTY( RuntimeState )
        int32 _health{ 0 }; ///< 0 이하면 부서졌다
        PROPERTY( RuntimeState )
        bool _bActed{ false };
    };

    /**
     * @class BeastHuntBoard
     * @brief 말판 한 판입니다. 상태는 반사 칸이고 데이터는 `bind` 로 다시 겁니다.
     */
    REFLECT()
    class SW_KIT_API BeastHuntBoard
    {
    public:
        REFLECT_BODY();

        /** @brief @p def 로 새 판을 놓습니다. 말판이 없거나 데이터가 틀리면 false 입니다. */
        [[nodiscard]] bool start( const BeastHuntBoardDef& def );
        /** @brief 상태를 읽은 뒤 데이터를 다시 겁니다. 맞지 않으면 false 입니다. */
        [[nodiscard]] bool bind( const BeastHuntBoardDef& def );
        void               moveCursor( int32 stepX, int32 stepY );
        /** @brief 커서 자리에서 말을 고르거나, 고른 말을 옮겨 칩니다. 움직일 수 있는 말이 없으면 차례가 넘어갑니다. */
        void confirm();
        /** @brief 차례를 넘기고 상대가 둡니다. */
        void endTurn();

        const vector<BeastHuntBoardPiece>& getPieces() const { return _listPiece; }
        const BeastHuntBoardDef*           findDef() const { return _pDef; }
        BeastHuntBoardResult               getResult() const { return _result; }
        int32                              getCursorX() const { return _cursorX; }
        int32                              getCursorY() const { return _cursorY; }
        int32                              getTurnCount() const { return _turnCount; }
        int32                              getPoints( BeastHuntBoardSide side ) const { return side == BeastHuntBoardSide::Hunter ? _hunterPoints : _beastPoints; }
        /** @brief 고른 말 번호입니다. 고르지 않았으면 빈 값입니다. */
        optional<int32> findSelected() const;

    private:
        BeastHuntBoardSide       getSide( size_t index ) const { return _pDef->_listPlacement[index]._side; }
        const BeastHuntPieceDef& getPieceDef( size_t index ) const { return *_pDef->findPiece( _pDef->_listPlacement[index]._piece ); }
        /** @brief 살아 있는 말이 (@p x, @p y) 에 있으면 그 번호입니다. */
        optional<int32> findPieceAt( int32 x, int32 y ) const;
        /** @brief 말 @p index 가 (@p x, @p y) 로 갈 수 있는지입니다(제자리 포함). */
        bool canMove( size_t index, int32 x, int32 y ) const;
        /** @brief 말 @p index 가 (@p x, @p y) 에 섰을 때 칠 상대입니다. */
        optional<int32> findTarget( size_t index, int32 x, int32 y ) const;
        int32           computeDamage( size_t attacker, int32 x, int32 y, size_t target ) const;
        /** @brief 말 @p index 를 옮기고 칠 상대가 있으면 칩니다. */
        void act( size_t index, int32 x, int32 y );
        void playBeastTurn();
        void refresh( BeastHuntBoardSide side );
        bool hasReadyPiece( BeastHuntBoardSide side ) const;
        void judge();

    private:
        const BeastHuntBoardDef* _pDef{ nullptr };

        PROPERTY( RuntimeState )
        vector<BeastHuntBoardPiece> _listPiece{};
        PROPERTY( RuntimeState )
        int32 _cursorX{ 0 };
        PROPERTY( RuntimeState )
        int32 _cursorY{ 0 };
        PROPERTY( RuntimeState )
        int32 _selected{ 0 }; ///< 0 이면 없음, 그 밖은 말 번호 + 1
        PROPERTY( RuntimeState )
        int32 _movesLeft{ 0 };
        PROPERTY( RuntimeState )
        int32 _turnCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _hunterPoints{ 0 };
        PROPERTY( RuntimeState )
        int32 _beastPoints{ 0 };
        PROPERTY( RuntimeState )
        BeastHuntBoardResult _result{ BeastHuntBoardResult::Playing };
    };
} // namespace sw
