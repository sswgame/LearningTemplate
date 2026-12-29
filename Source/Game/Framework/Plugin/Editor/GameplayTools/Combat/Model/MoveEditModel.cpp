#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Combat/Model/MoveEditModel.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/EditorNaming.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        struct MoveEditModelInternal
        {
            // 원소 이름은 런타임 로더(`MoveCatalog::loadMove`)가 읽는 철자다.
            static constexpr const utf8* kMoveElement   = "Move";
            static constexpr const utf8* kHitboxElement = "Hitbox";
            static constexpr const utf8* kCancelElement = "Cancel";
            static constexpr const utf8* kNewMoveID     = "new_move";

            /** @brief 히트박스가 없는 기술에 처음 더하는 상자입니다(몸 앞 가슴 높이의 한 변 1 인 상자 — 단위는 게임이 정한다). */
            static constexpr float32 kNewHitboxCenterX = 0.5f;
            static constexpr float32 kNewHitboxCenterY = 1.0f;
            static constexpr float32 kNewHitboxSize    = 1.0f;
        };
    } // namespace

    MoveEditModel::MoveEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<MoveCatalog>{ stack, std::move( readInteraction ) }
        , _listMove{}
    {
    }

    void MoveEditModel::rebuildRows()
    {
        using Internal = MoveEditModelInternal;
        _listMove.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> listMove;
        collectChildren( getDocument().getParsed().getRootIndex(), Internal::kMoveElement, listMove );
        // 로더는 `<Move>` 를 문서 순서로 모두 넣는다(하나라도 틀리면 카탈로그 전체가 실패한다) — 번호로 짝짓는다. 수가 다르면 짝을 믿을 수 없어 행을 비운다.
        if ( matchRuntimeCount( listMove.size(), _runtime.getCount() ) == false )
            return;
        _listMove.reserve( listMove.size() );
        for ( size_t index = 0; index < listMove.size(); ++index )
        {
            MoveElements elements;
            elements._move = listMove[index];
            collectChildren( elements._move, Internal::kHitboxElement, elements._listHitbox );
            collectChildren( elements._move, Internal::kCancelElement, elements._listCancel );
            const MoveFrameData& move     = _runtime.getAt( index );
            const bool           bMatched = matchRuntimeCount( elements._listHitbox.size(), move._listHitbox.size() ) && matchRuntimeCount( elements._listCancel.size(), move._listCancel.size() );
            if ( bMatched == false )
            {
                _listMove.clear();
                return;
            }
            _listMove.push_back( std::move( elements ) );
        }
    }

    const MoveEditModel::MoveElements* MoveEditModel::findMoveElements( uint32 move ) const
    {
        return move < _listMove.size() ? &_listMove[move] : nullptr;
    }

    const MoveFrameData* MoveEditModel::findMove( uint32 move ) const
    {
        return move < _listMove.size() ? &_runtime.getAt( move ) : nullptr;
    }

    MoveEditModel::FrameSummary MoveEditModel::computeSummary( uint32 move ) const
    {
        FrameSummary         summary{};
        const MoveFrameData* pMove = findMove( move );
        if ( pMove == nullptr )
            return summary;
        summary._totalFrames = pMove->getTotalFrames();
        // 첫 지속 프레임에 닿았다고 보고 런타임 진행기로 이득을 잰다 — 식을 여기 다시 적지 않는다
        MoveTimeline timeline;
        if ( timeline.restoreState( *pMove, pMove->_startup, 0, false, false ) )
        {
            summary._hitAdvantage   = timeline.computeFrameAdvantage( false );
            summary._blockAdvantage = timeline.computeFrameAdvantage( true );
        }
        return summary;
    }

    bool MoveEditModel::moveFrameEdge( uint32 move, MoveFrameEdge edge, int32 deltaFrames )
    {
        const MoveElements*  pElements = findMoveElements( move );
        const MoveFrameData* pMove     = findMove( move );
        if ( pElements == nullptr || pMove == nullptr )
            return false;
        int32 startup  = pMove->_startup;
        int32 active   = pMove->_active;
        int32 recovery = pMove->_recovery;
        switch ( edge )
        {
            case MoveFrameEdge::StartupEnd:
            {
                // 발생이 늘면 지속이 준다 — 지속은 한 프레임 아래로 줄지 않는다
                const int32 moved = MathUtil::clamp( startup + deltaFrames, 1, startup + active - 1 ) - startup;
                startup += moved;
                active -= moved;
                break;
            }
            case MoveFrameEdge::ActiveSpan:
            {
                const int32 moved = MathUtil::clamp( startup + deltaFrames, 1, startup + recovery ) - startup;
                startup += moved;
                recovery -= moved;
                break;
            }
            case MoveFrameEdge::ActiveEnd:
            {
                const int32 moved = MathUtil::clamp( active + deltaFrames, 1, active + recovery ) - active;
                active += moved;
                recovery -= moved;
                break;
            }
            case MoveFrameEdge::RecoveryEnd:
            {
                recovery = MathUtil::max( recovery + deltaFrames, 0 );
                break;
            }
        }
        // 바뀐 칸만 적는다 — 적지 않아 기본값이던 칸을 같은 값으로 굳히지 않는다
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( startup != pMove->_startup )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_startup ), startup ) );
        if ( active != pMove->_active )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_active ), active ) );
        if ( recovery != pMove->_recovery )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_recovery ), recovery ) );
        return listAttribute.empty() == false && setAttributes( pElements->_move, listAttribute );
    }

    bool MoveEditModel::setMoveInteger( uint32 move, string_view attribute, int32 value )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && setAttributes( pElements->_move, { makeInteger( attribute, value ) } );
    }

    bool MoveEditModel::setMoveNumber( uint32 move, string_view attribute, float32 value )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && setAttributes( pElements->_move, { makeNumber( attribute, value ) } );
    }

    bool MoveEditModel::setHitboxRectangle( uint32 move, uint32 hitbox, const float2& center, const float2& size )
    {
        const MoveElements* pElements = findMoveElements( move );
        if ( pElements == nullptr || hitbox >= pElements->_listHitbox.size() )
            return false;
        // 바뀐 칸만 적는다 — 가운데만 옮기면 크기 칸은 그대로다
        const MoveHitbox&              box    = _runtime.getAt( move )._listHitbox[hitbox];
        const float32                  width  = MathUtil::max( size._x, 0.0f );
        const float32                  height = MathUtil::max( size._y, 0.0f );
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( center._x != box._x )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_x ), center._x ) );
        if ( center._y != box._y )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_y ), center._y ) );
        if ( width != box._width )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_width ), width ) );
        if ( height != box._height )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_height ), height ) );
        return listAttribute.empty() == false && setAttributes( pElements->_listHitbox[hitbox], listAttribute );
    }

    bool MoveEditModel::setFrameSpan( int32 element, string_view fromName, string_view toName, int32 fromFrame, int32 toFrame )
    {
        return setAttributes( element, { makeInteger( fromName, fromFrame ), makeInteger( toName, MathUtil::max( toFrame, fromFrame ) ) } );
    }

    bool MoveEditModel::setHitboxFrames( uint32 move, uint32 hitbox, int32 fromFrame, int32 toFrame )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && hitbox < pElements->_listHitbox.size() &&
               setFrameSpan( pElements->_listHitbox[hitbox], XMLFields::getFieldAttributeName( &MoveHitbox::_fromFrame ), XMLFields::getFieldAttributeName( &MoveHitbox::_toFrame ), fromFrame, toFrame );
    }

    bool MoveEditModel::setCancelFrames( uint32 move, uint32 cancel, int32 fromFrame, int32 toFrame )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && cancel < pElements->_listCancel.size() &&
               setFrameSpan( pElements->_listCancel[cancel], XMLFields::getFieldAttributeName( &MoveCancelWindow::_fromFrame ), XMLFields::getFieldAttributeName( &MoveCancelWindow::_toFrame ), fromFrame, toFrame );
    }

    bool MoveEditModel::addHitbox( uint32 move )
    {
        using Internal                 = MoveEditModelInternal;
        const MoveElements*  pElements = findMoveElements( move );
        const MoveFrameData* pMove     = findMove( move );
        if ( pElements == nullptr || pMove == nullptr )
            return false;
        MoveHitbox box{};
        box._x      = Internal::kNewHitboxCenterX;
        box._y      = Internal::kNewHitboxCenterY;
        box._width  = Internal::kNewHitboxSize;
        box._height = Internal::kNewHitboxSize;
        if ( pMove->_listHitbox.empty() == false )
            box = pMove->_listHitbox.back();
        return addElement( pElements->_move, Internal::kHitboxElement,
                           { makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_x ), box._x ), makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_y ), box._y ),
                             makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_width ), box._width ), makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_height ), box._height ) } );
    }

    bool MoveEditModel::removeHitbox( uint32 move, uint32 hitbox )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && hitbox < pElements->_listHitbox.size() && removeElement( pElements->_listHitbox[hitbox] );
    }

    optional<uint32> MoveEditModel::addMove()
    {
        using Internal = MoveEditModelInternal;
        if ( getDocument().isParsed() == false )
            return nullopt;
        const hashed_string id = EditorNaming::makeUniqueInterned( Internal::kNewMoveID, "_", [this]( const hashed_string& name )
        { return _runtime.find( name ) != nullptr; } );
        if ( addElement( getDocument().getParsed().getRootIndex(), Internal::kMoveElement, {
                                                                                               CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &MoveFrameData::_id ), string( id.view() ) }
        } ) == false )
            return nullopt;
        // 새 기술은 문서의 마지막 `<Move>` 다
        return _listMove.empty() ? nullopt : optional<uint32>{ static_cast<uint32>( _listMove.size() ) - 1 };
    }

    bool MoveEditModel::removeMove( uint32 move )
    {
        const MoveElements* pElements = findMoveElements( move );
        return pElements != nullptr && removeElement( pElements->_move );
    }
} // namespace sw::editor
