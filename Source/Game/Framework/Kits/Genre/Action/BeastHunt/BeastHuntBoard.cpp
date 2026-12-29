#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

namespace sw
{
    namespace
    {
        struct BeastHuntBoardInternal
        {
            static constexpr int32 kKillScore   = 1000;
            static constexpr int32 kPointScore  = 100;
            static constexpr int32 kDamageScore = 10;

            static int32 computeDistance( int32 x, int32 y, int32 otherX, int32 otherY ) { return MathUtil::abs( x - otherX ) + MathUtil::abs( y - otherY ); }
        };
    } // namespace

    const utf8* BeastHuntBoardDef::findProblem() const
    {
        // 줄 `_size` 개, 줄 사이 `/`
        if ( static_cast<int32>( _terrain.size() ) != _size * ( _size + 1 ) - 1 )
            return "terrain needs size rows of size cells separated by '/'";
        for ( int32 index = 0; index < static_cast<int32>( _terrain.size() ); ++index )
        {
            const utf8 cell       = _terrain[static_cast<size_t>( index )];
            const bool bSeparator = index % ( _size + 1 ) == _size;
            const bool bGround    = cell == '.' || cell == '^';
            const bool bKnown     = bGround || cell == '~';
            const bool bFits      = bSeparator ? cell == '/' : bKnown;
            if ( bFits == false )
                return "terrain has a character other than '.', '^', '~' and the row separator";
        }
        bool bHunter = false;
        bool bBeast  = false;
        for ( size_t index = 0; index < _listPlacement.size(); ++index )
        {
            const BeastHuntPlacementDef& placement = _listPlacement[index];
            if ( findPiece( placement._piece ) == nullptr )
                return "a <Place> names an unknown <Piece>";
            const bool bInside = placement._x < _size && placement._y < _size;
            if ( bInside == false )
                return "a <Place> is outside the board";
            for ( size_t other = 0; other < index; ++other )
            {
                const bool bSameCell = _listPlacement[other]._x == placement._x && _listPlacement[other]._y == placement._y;
                if ( bSameCell )
                    return "two <Place> share a cell";
            }
            bHunter = bHunter || placement._side == BeastHuntBoardSide::Hunter;
            bBeast  = bBeast || placement._side == BeastHuntBoardSide::Beast;
        }
        const bool bBothSides = bHunter && bBeast;
        return bBothSides ? "" : "both sides need a <Place>";
    }

    const BeastHuntPieceDef* BeastHuntBoardDef::findPiece( const hashed_string& id ) const
    {
        for ( const BeastHuntPieceDef& piece : _listPiece )
        {
            if ( piece._id == id )
                return &piece;
        }
        return nullptr;
    }

    int32 BeastHuntBoardDef::findTerrain( int32 x, int32 y ) const
    {
        const utf8 cell = _terrain[MathUtil::multiplySize( y, _size + 1 ) + static_cast<size_t>( x )];
        if ( cell == '^' )
            return 1;
        return cell == '~' ? -1 : 0;
    }

    bool BeastHuntBoard::start( const BeastHuntBoardDef& def )
    {
        if ( def._size <= 0 || def.findProblem()[0] != '\0' )
            return false;
        *this = BeastHuntBoard{};
        _pDef = &def;
        for ( const BeastHuntPlacementDef& placement : def._listPlacement )
        {
            BeastHuntBoardPiece piece;
            piece._x      = placement._x;
            piece._y      = placement._y;
            piece._health = def.findPiece( placement._piece )->_health;
            _listPiece.push_back( piece );
        }
        _movesLeft = def._movesPerTurn;
        return true;
    }

    bool BeastHuntBoard::bind( const BeastHuntBoardDef& def )
    {
        if ( def._size <= 0 || def.findProblem()[0] != '\0' )
            return false;
        if ( _listPiece.size() != def._listPlacement.size() )
            return false;
        for ( const BeastHuntBoardPiece& piece : _listPiece )
        {
            const bool bInsideX = 0 <= piece._x && piece._x < def._size;
            const bool bInsideY = 0 <= piece._y && piece._y < def._size;
            if ( bInsideX == false || bInsideY == false )
                return false;
        }
        const bool bCursorX  = 0 <= _cursorX && _cursorX < def._size;
        const bool bCursorY  = 0 <= _cursorY && _cursorY < def._size;
        const bool bSelected = 0 <= _selected && _selected <= static_cast<int32>( _listPiece.size() );
        const bool bCursor   = bCursorX && bCursorY;
        if ( bCursor == false || bSelected == false )
            return false;
        _pDef = &def;
        return true;
    }

    void BeastHuntBoard::moveCursor( int32 stepX, int32 stepY )
    {
        if ( _pDef == nullptr )
            return;
        _cursorX = MathUtil::clamp( _cursorX + stepX, 0, _pDef->_size - 1 );
        _cursorY = MathUtil::clamp( _cursorY + stepY, 0, _pDef->_size - 1 );
    }

    void BeastHuntBoard::confirm()
    {
        if ( _pDef == nullptr || _result != BeastHuntBoardResult::Playing )
            return;
        const optional<int32> here    = findPieceAt( _cursorX, _cursorY );
        bool                  bPicked = false;
        if ( here.has_value() )
        {
            const size_t index = static_cast<size_t>( *here );
            bPicked            = getSide( index ) == BeastHuntBoardSide::Hunter && _listPiece[index]._bActed == false;
        }
        const optional<int32> selected = findSelected();
        const bool            bSwitch  = bPicked && here != selected;
        if ( selected.has_value() == false || bSwitch )
        {
            _selected = bPicked ? *here + 1 : 0;
            return;
        }
        const size_t index = static_cast<size_t>( *selected );
        _selected          = 0;
        if ( canMove( index, _cursorX, _cursorY ) == false )
            return;
        act( index, _cursorX, _cursorY );
        --_movesLeft;
        const bool bSpent = _movesLeft <= 0 || hasReadyPiece( BeastHuntBoardSide::Hunter ) == false;
        if ( bSpent && _result == BeastHuntBoardResult::Playing )
            endTurn();
    }

    void BeastHuntBoard::endTurn()
    {
        if ( _pDef == nullptr || _result != BeastHuntBoardResult::Playing )
            return;
        _selected = 0;
        refresh( BeastHuntBoardSide::Beast );
        playBeastTurn();
        refresh( BeastHuntBoardSide::Hunter );
        _movesLeft = _pDef->_movesPerTurn;
        ++_turnCount;
    }

    optional<int32> BeastHuntBoard::findSelected() const
    {
        return _selected > 0 ? optional<int32>{ _selected - 1 } : nullopt;
    }

    optional<int32> BeastHuntBoard::findPieceAt( int32 x, int32 y ) const
    {
        for ( size_t index = 0; index < _listPiece.size(); ++index )
        {
            const BeastHuntBoardPiece& piece = _listPiece[index];
            const bool                 bHere = piece._x == x && piece._y == y;
            if ( bHere && piece._health > 0 )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    bool BeastHuntBoard::canMove( size_t index, int32 x, int32 y ) const
    {
        const BeastHuntBoardPiece& piece    = _listPiece[index];
        const int32                distance = BeastHuntBoardInternal::computeDistance( piece._x, piece._y, x, y );
        const optional<int32>      there    = findPieceAt( x, y );
        const bool                 bFree    = there.has_value() == false || *there == static_cast<int32>( index );
        return bFree && distance <= getPieceDef( index )._move;
    }

    optional<int32> BeastHuntBoard::findTarget( size_t index, int32 x, int32 y ) const
    {
        optional<int32> found;
        for ( size_t other = 0; other < _listPiece.size(); ++other )
        {
            const BeastHuntBoardPiece& piece  = _listPiece[other];
            const bool                 bEnemy = piece._health > 0 && getSide( other ) != getSide( index );
            if ( bEnemy == false || BeastHuntBoardInternal::computeDistance( x, y, piece._x, piece._y ) > getPieceDef( index )._range )
                continue;
            if ( found.has_value() == false || piece._health < _listPiece[static_cast<size_t>( *found )]._health )
                found = static_cast<int32>( other );
        }
        return found;
    }

    int32 BeastHuntBoard::computeDamage( size_t attacker, int32 x, int32 y, size_t target ) const
    {
        const BeastHuntBoardPiece& other = _listPiece[target];
        return MathUtil::max( 1, getPieceDef( attacker )._attack + _pDef->findTerrain( x, y ) - _pDef->findTerrain( other._x, other._y ) );
    }

    void BeastHuntBoard::act( size_t index, int32 x, int32 y )
    {
        const optional<int32> target = findTarget( index, x, y );
        _listPiece[index]._x         = x;
        _listPiece[index]._y         = y;
        _listPiece[index]._bActed    = true;
        if ( target.has_value() == false )
            return;
        const size_t other = static_cast<size_t>( *target );
        if ( DepletionUtil::take( _listPiece[other]._health, computeDamage( index, x, y, other ) )._bDepleted == SW_FALSE )
            return;
        int32& points = getSide( index ) == BeastHuntBoardSide::Hunter ? _hunterPoints : _beastPoints;
        points += getPieceDef( other )._points;
        judge();
    }

    void BeastHuntBoard::playBeastTurn()
    {
        using Internal = BeastHuntBoardInternal;

        for ( int32 move = 0; move < _pDef->_movesPerTurn && _result == BeastHuntBoardResult::Playing; ++move )
        {
            optional<int32> bestScore;
            size_t          bestPiece = 0;
            int32           bestX     = 0;
            int32           bestY     = 0;
            for ( size_t index = 0; index < _listPiece.size(); ++index )
            {
                const BeastHuntBoardPiece& piece  = _listPiece[index];
                const bool                 bReady = piece._health > 0 && piece._bActed == false;
                if ( bReady == false || getSide( index ) != BeastHuntBoardSide::Beast )
                    continue;
                for ( int32 cell = 0; cell < _pDef->_size * _pDef->_size; ++cell )
                {
                    const int32 x = cell % _pDef->_size;
                    const int32 y = cell / _pDef->_size;
                    if ( canMove( index, x, y ) == false )
                        continue;
                    // 가장 가까운 상대에게 다가가는 것이 바탕이고, 칠 수 있으면 피해, 부술 수 있으면 그 점수를 더한다
                    int32 nearest = _pDef->_size * 2;
                    for ( size_t other = 0; other < _listPiece.size(); ++other )
                    {
                        const bool bEnemy = _listPiece[other]._health > 0 && getSide( other ) == BeastHuntBoardSide::Hunter;
                        if ( bEnemy )
                            nearest = MathUtil::min( nearest, Internal::computeDistance( x, y, _listPiece[other]._x, _listPiece[other]._y ) );
                    }
                    int32                 score  = -nearest;
                    const optional<int32> target = findTarget( index, x, y );
                    if ( target.has_value() )
                    {
                        const size_t other  = static_cast<size_t>( *target );
                        const int32  damage = computeDamage( index, x, y, other );
                        score += damage * Internal::kDamageScore;
                        if ( damage >= _listPiece[other]._health )
                            score += Internal::kKillScore + getPieceDef( other )._points * Internal::kPointScore;
                    }
                    if ( bestScore.has_value() == false || score > *bestScore )
                    {
                        bestScore = score;
                        bestPiece = index;
                        bestX     = x;
                        bestY     = y;
                    }
                }
            }
            if ( bestScore.has_value() == false )
                return;
            act( bestPiece, bestX, bestY );
        }
    }

    void BeastHuntBoard::refresh( BeastHuntBoardSide side )
    {
        for ( size_t index = 0; index < _listPiece.size(); ++index )
        {
            if ( getSide( index ) == side )
                _listPiece[index]._bActed = false;
        }
    }

    bool BeastHuntBoard::hasReadyPiece( BeastHuntBoardSide side ) const
    {
        for ( size_t index = 0; index < _listPiece.size(); ++index )
        {
            const BeastHuntBoardPiece& piece  = _listPiece[index];
            const bool                 bReady = piece._health > 0 && piece._bActed == false;
            if ( bReady && getSide( index ) == side )
                return true;
        }
        return false;
    }

    void BeastHuntBoard::judge()
    {
        bool bHunterLeft = false;
        bool bBeastLeft  = false;
        for ( size_t index = 0; index < _listPiece.size(); ++index )
        {
            if ( _listPiece[index]._health <= 0 )
                continue;
            bHunterLeft = bHunterLeft || getSide( index ) == BeastHuntBoardSide::Hunter;
            bBeastLeft  = bBeastLeft || getSide( index ) == BeastHuntBoardSide::Beast;
        }
        const bool bWon  = _hunterPoints >= _pDef->_victory || bBeastLeft == false;
        const bool bLost = _beastPoints >= _pDef->_victory || bHunterLeft == false;
        if ( bWon )
            _result = BeastHuntBoardResult::Won;
        else if ( bLost )
            _result = BeastHuntBoardResult::Lost;
    }
} // namespace sw
