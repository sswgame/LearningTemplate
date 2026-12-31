#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Combat/Model/MoveEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/EditorNaming.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

namespace sw::editor
{
    namespace
    {
        constexpr const utf8* kNewMoveID = "new_move";

        /** @brief 히트박스가 없는 기술에 처음 더하는 상자입니다(몸 앞 가슴 높이의 한 변 1 인 상자 — 단위는 게임이 정한다). */
        constexpr float32 kNewHitboxCenterX = 0.5f;
        constexpr float32 kNewHitboxCenterY = 1.0f;
        constexpr float32 kNewHitboxSize    = 1.0f;
    } // namespace

    MoveEditModel::MoveEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, MoveCatalog::kAssetType, std::move( readInteraction ) }
        , _moveCatalog{}
        , _pFighterCatalog{ make_unique<FighterCatalog>() }
        , _listMove{}
    {
    }

    MoveEditModel::~MoveEditModel() = default;

    bool MoveEditModel::canOpenPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, MoveCatalog::kAssetType ) || AssetRefBase::isPathOfTarget( assetPath, FighterCatalog::kAssetType );
    }

    bool MoveEditModel::isFighterDocument() const
    {
        const CatalogXMLText& parsed = getDocument().getParsed();
        return parsed.isParsed() && StringUtil::equals( parsed.getElement( parsed.getRootIndex() )._name, FighterCatalog::kXMLRootName, TextCase::IgnoreCase );
    }

    bool MoveEditModel::loadRuntime( string_view text )
    {
        const string& typeLabel = getSession().getTypeLabel();
        return isFighterDocument() ? _pFighterCatalog->loadFromDetachedText( text, typeLabel ) : _moveCatalog.loadFromDetachedText( text, typeLabel );
    }

    const AssetTypeDesc& MoveEditModel::getDocumentType() const
    {
        return isFighterDocument() ? FighterCatalog::kAssetType : MoveCatalog::kAssetType;
    }

    void MoveEditModel::rebuildRows()
    {
        _listMove.clear();
        if ( isRuntimeLoaded() == false )
            return;
        if ( isFighterDocument() )
            rebuildFighterRows();
        else
            rebuildMoveRows();
    }

    void MoveEditModel::rebuildMoveRows()
    {
        vector<int32> listMove;
        collectChildren( getDocument().getParsed().getRootIndex(), MoveCatalog::kMoveElement, listMove );
        // 로더는 `<Move>` 를 문서 순서로 모두 넣는다(하나라도 틀리면 카탈로그 전체가 실패한다) — 번호로 짝짓는다. 수가 다르면 짝을 믿을 수 없어 행을 비운다.
        if ( matchRuntimeCount( listMove.size(), _moveCatalog.getCount() ) == false )
            return;
        const string hitboxName = XMLFields::getFieldAttributeName( &MoveFrameData::_listHitbox );
        const string cancelName = XMLFields::getFieldAttributeName( &MoveFrameData::_listCancel );
        _listMove.reserve( listMove.size() );
        for ( size_t index = 0; index < listMove.size(); ++index )
        {
            const MoveFrameData& move = _moveCatalog.getAt( index );
            MoveRow              row;
            row._move  = listMove[index];
            row._pMove = &move;
            row._label = move._id.c_str();
            collectChildren( row._move, hitboxName, row._listHitbox );
            collectChildren( row._move, cancelName, row._listCancel );
            const bool bMatched = matchRuntimeCount( row._listHitbox.size(), move._listHitbox.size() ) && matchRuntimeCount( row._listCancel.size(), move._listCancel.size() );
            if ( bMatched == false )
            {
                _listMove.clear();
                return;
            }
            _listMove.push_back( std::move( row ) );
        }
    }

    void MoveEditModel::rebuildFighterRows()
    {
        const CatalogXMLText& parsed     = getDocument().getParsed();
        const string          idName     = XMLFields::getFieldAttributeName( &MoveFrameData::_id );
        const string          hitboxName = XMLFields::getFieldAttributeName( &MoveFrameData::_listHitbox );
        const string          cancelName = XMLFields::getFieldAttributeName( &MoveFrameData::_listCancel );
        vector<int32>         listFighter;
        vector<int32>         listMove;
        collectChildren( parsed.getRootIndex(), FighterCatalog::kFighterElement, listFighter );
        for ( const int32 fighterElement : listFighter )
        {
            const string_view fighterID = parsed.getElement( fighterElement ).getAttributeValue( XMLFields::getFieldAttributeName( &FighterDef::_id ) );
            const bool        bAbstract = parsed.getElement( fighterElement ).findAttribute( DataCatalogInheritance::kAbstractAttribute ).has_value();
            collectChildren( fighterElement, MoveCatalog::kMoveElement, listMove );
            for ( const int32 moveElement : listMove )
            {
                // 상속이 기술 목록의 순서를 바꾸므로(`_after`) 번호가 아니라 id 로 짝짓는다
                const string_view moveID   = parsed.getElement( moveElement ).getAttributeValue( idName );
                const FighterDef* pFighter = bAbstract ? findFighterWithInheritedMove( listFighter, fighterID, moveID ) : _pFighterCatalog->find( hashed_string( fighterID ) );
                if ( pFighter == nullptr )
                    continue;
                const optional<int32> index = pFighter->findMoveIndex( hashed_string( moveID ) );
                if ( index.has_value() == false )
                    continue;
                const FighterMove& move = pFighter->_listMove[static_cast<size_t>( *index )];
                MoveRow            row;
                row._move  = moveElement;
                row._pMove = &move;
                row._label = string( fighterID );
                row._label.append( 1, '/' );
                row._label.append( moveID );
                collectChildren( moveElement, hitboxName, row._listHitbox );
                collectChildren( moveElement, cancelName, row._listCancel );
                // 물려받은 히트박스 · 캔슬 창은 이 원소에 없어 번호로 짝지을 수 없다 — 그 목록은 비워 편집을 거절한다
                if ( row._listHitbox.size() != move._listHitbox.size() )
                    row._listHitbox.clear();
                if ( row._listCancel.size() != move._listCancel.size() )
                    row._listCancel.clear();
                _listMove.push_back( std::move( row ) );
            }
        }
    }

    const FighterDef* MoveEditModel::findFighterWithInheritedMove( const vector<int32>& listFighter, string_view templateID, string_view moveID ) const
    {
        const CatalogXMLText& parsed        = getDocument().getParsed();
        const string          fighterIDName = XMLFields::getFieldAttributeName( &FighterDef::_id );
        const string          moveIDName    = XMLFields::getFieldAttributeName( &MoveFrameData::_id );
        vector<int32>         listMove;
        for ( const int32 fighterElement : listFighter )
        {
            const FighterDef* pFighter = _pFighterCatalog->find( hashed_string( parsed.getElement( fighterElement ).getAttributeValue( fighterIDName ) ) );
            if ( pFighter == nullptr )
                continue;
            const int32* pLink = &fighterElement;
            while ( pLink != nullptr ) // 런타임이 읽은 글이라 부모 사슬에 순환이 없다
            {
                if ( parsed.getElement( *pLink ).getAttributeValue( fighterIDName ) == templateID )
                    return pFighter;
                collectChildren( *pLink, MoveCatalog::kMoveElement, listMove );
                if ( ContainerUtil::containsIf( listMove, [&]( const int32 element )
                { return parsed.getElement( element ).getAttributeValue( moveIDName ) == moveID; } ) )
                    break; // 사슬의 이 캐릭터가 그 기술을 고쳐 적었다 — 값이 틀의 것이 아니다
                const string_view baseID = parsed.getElement( *pLink ).getAttributeValue( AssetXMLFormat::kBaseAttribute );
                pLink                    = VectorUtil::findIf( listFighter, [&]( const int32 element )
                { return baseID.empty() == false && parsed.getElement( element ).getAttributeValue( fighterIDName ) == baseID; } );
            }
        }
        return nullptr;
    }

    const MoveEditModel::MoveRow* MoveEditModel::findRow( uint32 move ) const
    {
        return move < _listMove.size() ? &_listMove[move] : nullptr;
    }

    const MoveFrameData& MoveEditModel::getMove( uint32 move ) const
    {
        return *_listMove[move]._pMove;
    }

    const string& MoveEditModel::getMoveLabel( uint32 move ) const
    {
        return _listMove[move]._label;
    }

    bool MoveEditModel::canAddMove() const
    {
        return isRuntimeLoaded() && isFighterDocument() == false;
    }

    bool MoveEditModel::hasOwnHitboxes( uint32 move ) const
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && pRow->_listHitbox.size() == pRow->_pMove->_listHitbox.size();
    }

    MoveEditModel::FrameSummary MoveEditModel::computeSummary( uint32 move ) const
    {
        FrameSummary   summary{};
        const MoveRow* pRow = findRow( move );
        if ( pRow == nullptr )
            return summary;
        const MoveFrameData& data = *pRow->_pMove;
        summary._totalFrames      = data.getTotalFrames();
        // 첫 지속 프레임에 닿았다고 보고 런타임 진행기로 이득을 잰다 — 식을 여기 다시 적지 않는다
        MoveTimeline timeline;
        if ( timeline.restoreState( data, data._startup, 0, false, false ) )
        {
            summary._hitAdvantage   = timeline.computeFrameAdvantage( false );
            summary._blockAdvantage = timeline.computeFrameAdvantage( true );
        }
        return summary;
    }

    bool MoveEditModel::moveFrameEdge( uint32 move, MoveFrameEdge edge, int32 deltaFrames )
    {
        const MoveRow* pRow = findRow( move );
        if ( pRow == nullptr )
            return false;
        const MoveFrameData& data     = *pRow->_pMove;
        int32                startup  = data._startup;
        int32                active   = data._active;
        int32                recovery = data._recovery;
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
        if ( startup != data._startup )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_startup ), startup ) );
        if ( active != data._active )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_active ), active ) );
        if ( recovery != data._recovery )
            listAttribute.push_back( makeInteger( XMLFields::getFieldAttributeName( &MoveFrameData::_recovery ), recovery ) );
        return listAttribute.empty() == false && setAttributes( pRow->_move, listAttribute );
    }

    bool MoveEditModel::setMoveInteger( uint32 move, string_view attribute, int32 value )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && setAttributes( pRow->_move, { makeInteger( attribute, value ) } );
    }

    bool MoveEditModel::setMoveNumber( uint32 move, string_view attribute, float32 value )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && setAttributes( pRow->_move, { makeNumber( attribute, value ) } );
    }

    bool MoveEditModel::setHitboxRectangle( uint32 move, uint32 hitbox, const float2& center, const float2& size )
    {
        const MoveRow* pRow = findRow( move );
        if ( pRow == nullptr || hitbox >= pRow->_listHitbox.size() )
            return false;
        // 바뀐 칸만 적는다 — 가운데만 옮기면 크기 칸은 그대로다
        const MoveHitbox&              box    = pRow->_pMove->_listHitbox[hitbox];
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
        return listAttribute.empty() == false && setAttributes( pRow->_listHitbox[hitbox], listAttribute );
    }

    bool MoveEditModel::setFrameSpan( int32 element, string_view fromName, string_view toName, int32 fromFrame, int32 toFrame )
    {
        return setAttributes( element, { makeInteger( fromName, fromFrame ), makeInteger( toName, MathUtil::max( toFrame, fromFrame ) ) } );
    }

    bool MoveEditModel::setHitboxFrames( uint32 move, uint32 hitbox, int32 fromFrame, int32 toFrame )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && hitbox < pRow->_listHitbox.size() &&
               setFrameSpan( pRow->_listHitbox[hitbox], XMLFields::getFieldAttributeName( &MoveHitbox::_fromFrame ), XMLFields::getFieldAttributeName( &MoveHitbox::_toFrame ), fromFrame, toFrame );
    }

    bool MoveEditModel::setCancelFrames( uint32 move, uint32 cancel, int32 fromFrame, int32 toFrame )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && cancel < pRow->_listCancel.size() &&
               setFrameSpan( pRow->_listCancel[cancel], XMLFields::getFieldAttributeName( &MoveCancelWindow::_fromFrame ), XMLFields::getFieldAttributeName( &MoveCancelWindow::_toFrame ), fromFrame, toFrame );
    }

    bool MoveEditModel::addHitbox( uint32 move )
    {
        const MoveRow* pRow = findRow( move );
        // 물려받은 히트박스가 있는 기술에 원소를 더하면 상속을 합친 결과가 어떻게 될지 여기서 알 수 없다 — 정의한 곳에서 더한다
        if ( pRow == nullptr || hasOwnHitboxes( move ) == false )
            return false;
        MoveHitbox box{};
        box._x      = kNewHitboxCenterX;
        box._y      = kNewHitboxCenterY;
        box._width  = kNewHitboxSize;
        box._height = kNewHitboxSize;
        if ( pRow->_pMove->_listHitbox.empty() == false )
            box = pRow->_pMove->_listHitbox.back();
        return addElement( pRow->_move, XMLFields::getFieldAttributeName( &MoveFrameData::_listHitbox ),
                           { makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_x ), box._x ), makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_y ), box._y ),
                             makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_width ), box._width ), makeNumber( XMLFields::getFieldAttributeName( &MoveHitbox::_height ), box._height ) } );
    }

    bool MoveEditModel::removeHitbox( uint32 move, uint32 hitbox )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && hitbox < pRow->_listHitbox.size() && removeElement( pRow->_listHitbox[hitbox] );
    }

    optional<uint32> MoveEditModel::addMove()
    {
        if ( canAddMove() == false )
            return nullopt;
        const hashed_string id = EditorNaming::makeUniqueInterned( kNewMoveID, "_", [this]( const hashed_string& name )
        { return _moveCatalog.find( name ) != nullptr; } );
        if ( addElement( getDocument().getParsed().getRootIndex(), MoveCatalog::kMoveElement, {
                                                                                                  CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &MoveFrameData::_id ), string( id.view() ) }
        } ) == false )
            return nullopt;
        // 새 기술은 문서의 마지막 `<Move>` 다
        return _listMove.empty() ? nullopt : optional<uint32>{ static_cast<uint32>( _listMove.size() ) - 1 };
    }

    bool MoveEditModel::removeMove( uint32 move )
    {
        const MoveRow* pRow = findRow( move );
        return pRow != nullptr && removeElement( pRow->_move );
    }
} // namespace sw::editor
