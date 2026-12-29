#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    MoveFrameData::MoveFrameData()
        : _listHitbox{}
        , _listCancel{}
        , _bLauncher{ SW_FALSE }
        , _bKnockdown{ SW_FALSE }
        , _bWallSplat{ SW_FALSE }
        , _bUnblockable{ SW_FALSE }
    {
    }

    bool MoveFrameData::readChildren( const XMLNode& node, ValidationContext& context )
    {
        const utf8* const pID = _id.c_str();
        if ( _name.empty() )
            _name = pID;
        const int32 lastFrame = getTotalFrames();
        const bool  bHitboxes = GameDataXML::readChildrenInto( node, "Hitbox", _listHitbox, [&]( const XMLNode& child, MoveHitbox& outHitbox )
        {
            // 프레임 구간을 적지 않으면 기술의 활성 구간이다(이 기술의 데이터에서 온 값). readProperties 는 적지 않은 칸을 0 으로 되돌리므로 덮어쓰기로 읽는다.
            outHitbox._fromFrame = _startup;
            outHitbox._toFrame   = getLastActiveFrame();
            if ( XMLFields::overlayProperties( child, outHitbox, context ) == false ) // 크기 >= 0 · to >= from · 모양은 ENUM() 이름
                return false;
            if ( outHitbox._fromFrame > lastFrame )
            {
                context.addError( "FrameData.MoveHitboxOutsideFrames", "move '%#' has a hitbox outside its frames", pID );
                return false;
            }
            return true;
        } );
        const bool  bCancels  = GameDataXML::readChildrenInto( node, "Cancel", _listCancel, [&]( const XMLNode& child, MoveCancelWindow& outWindow )
        {
            // 구간을 적지 않으면 활성 구간 다음부터 기술 끝까지다.
            outWindow._fromFrame = getLastActiveFrame() + 1;
            outWindow._toFrame   = lastFrame;
            if ( XMLFields::overlayProperties( child, outWindow, context ) == false ) // to >= from 은 PROPERTY 가 본다
                return false;
            const bool bNamesNothing = outWindow._listMoveID.empty() && outWindow._listGroup.empty();
            if ( bNamesNothing || outWindow._toFrame < outWindow._fromFrame )
            {
                context.addError( "FrameData.MoveEmptyCancelWindow", "move '%#' has an empty cancel window", pID );
                return false;
            }
            return true;
        } );
        return bHitboxes && bCancels;
    }

    MoveCancelWindow::MoveCancelWindow()
        : _bOnHitOnly{ SW_FALSE }
    {
    }

    bool MoveCancelWindow::canCancelInto( const MoveFrameData& move ) const
    {
        return VectorUtil::contains( _listMoveID, move._id ) || ( move._group.empty() == false && VectorUtil::contains( _listGroup, move._group ) );
    }

    // ------------------------------------------------------------------------------
    // MoveCatalog
    // ------------------------------------------------------------------------------
    MoveCatalog::MoveCatalog()
        : _comboCatalog{}
    {
    }

    XMLElementReadResult MoveCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<MoveCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MoveCatalog::loadMove>( "Move" ),
            Element::of<&MoveCatalog::loadCombo>( "Combo" ).uncounted(), // 기술 없이 콤보만 있는 파일은 빈 파일이다
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement ); // 콤보는 기술을 다 읽은 뒤에 이름을 본다
    }

    bool MoveCatalog::loadCombo( const XMLNode& node, ValidationContext& context )
    {
        auto [combo, bComboRead] = XMLFields::readProperties<MoveComboDef>( node, context );
        if ( bComboRead == false )
            return false;
        if ( combo._listMove.empty() )
        {
            context.addError( "FrameData.ComboNeedsMoves", "<Combo id=\"%#\"> needs moves=\"...\" with at least one move", combo._id.c_str() );
            return false;
        }
        vector<hashed_string> listName = combo._listMove;
        if ( combo._switchMove.empty() == false )
            listName.push_back( combo._switchMove );
        for ( const hashed_string& moveID : listName )
        {
            if ( find( moveID ) != nullptr )
                continue;
            context.addError( "FrameData.ComboUnknownMove", "<Combo id=\"%#\"> names move '%#' that no <Move> declares", combo._id.c_str(), moveID.c_str() );
            return false;
        }
        // 다음 단은 앞 단의 캔슬 창으로만 나간다. 묶음(group)을 빠뜨린 기술은 조용히 끊기므로 여기서 막는다.
        for ( size_t step = 1; step < combo._listMove.size(); ++step )
        {
            const MoveFrameData& next       = *find( combo._listMove[step] );
            const auto&          listWindow = find( combo._listMove[step - 1] )->_listCancel;
            if ( ContainerUtil::containsIf( listWindow, [&next]( const MoveCancelWindow& window )
            { return window.canCancelInto( next ); } ) )
                continue;
            context.addError( "FrameData.ComboUnreachableStep", "<Combo id=\"%#\"> cannot reach move '%#' - no <Cancel> of the move before it names it", combo._id.c_str(), next._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( combo, context, _comboCatalog );
    }

    bool MoveCatalog::loadMove( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 CommandMoveDef 의 초기값이다. 깨진 값 · 범위 밖 값 · 모르는 높이는 그 기술을 넣지 않는 오류다(자르지 않는다).
        auto [move, bValid] = XMLFields::readProperties<CommandMoveDef>( node, context );
        if ( move._id.empty() )
            return false;
        bValid = move.readChildren( node, context ) && bValid;
        if ( bValid == false )
        {
            context.addError( "FrameData.MoveInvalidFieldsSkipped", "move '%#' has invalid fields - skipped", move._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( move, context, *this );
    }

    // ------------------------------------------------------------------------------
    // MoveTimeline
    // ------------------------------------------------------------------------------
    MoveTimeline::MoveTimeline()
        : _move{}
    {
    }

    bool MoveTimeline::start( const MoveFrameData& move )
    {
        const bool bInvalid = move._startup < 1 || move._active < 1 || move._recovery < 0;
        if ( bInvalid )
        {
            SW_LOG_ERROR_ID( "FrameData.MoveTimelineRefusedMoveStartup", "MoveTimeline: refused move '%#' with startup %# active %# recovery %# - startup and active must be at least 1 and recovery must not be negative", move._id.c_str(),
                             move._startup, move._active, move._recovery );
            return false;
        }
        _move  = move;
        _frame = 1;
        _hitStop.clear();
        _bPlaying = SW_TRUE;
        _bContact = SW_FALSE;
        _bBlocked = SW_FALSE;
        return true;
    }

    void MoveTimeline::cancel()
    {
        _frame = 0;
        _hitStop.clear();
        _bPlaying = SW_FALSE;
        _bContact = SW_FALSE;
        _bBlocked = SW_FALSE;
    }

    bool MoveTimeline::restoreState( const MoveFrameData& move, int32 frame, int32 hitstopRemaining, bool bContact, bool bBlocked )
    {
        if ( hitstopRemaining < 0 || frame < 1 )
            return false;
        MoveTimeline restored;
        if ( restored.start( move ) == false )
            return false;
        if ( frame > restored._move.getTotalFrames() )
            return false;
        restored._frame = frame;
        (void)restored._hitStop.request( hitstopRemaining ); // 시작이 비운 시계라 그대로 든다
        restored._bContact = bContact ? SW_TRUE : SW_FALSE;
        restored._bBlocked = bContact && bBlocked ? SW_TRUE : SW_FALSE;
        *this              = std::move( restored );
        return true;
    }

    bool MoveTimeline::advanceFrame()
    {
        if ( _bPlaying == SW_FALSE )
            return false;
        if ( _hitStop.consumeFrame() )
            return false;
        ++_frame;
        if ( _frame > _move.getTotalFrames() )
            _bPlaying = SW_FALSE; // Finished — 프레임 번호는 남겨 둔다
        return true;
    }

    void MoveTimeline::registerContact( bool bBlocked )
    {
        if ( _bPlaying == SW_FALSE )
            return;
        _bContact = SW_TRUE;
        _bBlocked = bBlocked ? SW_TRUE : SW_FALSE;
        (void)_hitStop.request( _move._hitstop );
    }

    MovePhase MoveTimeline::getPhase() const
    {
        if ( _frame <= 0 )
            return MovePhase::Idle;
        if ( _frame > _move.getTotalFrames() )
            return MovePhase::Finished;
        if ( _frame < _move._startup )
            return MovePhase::Startup;
        if ( _frame <= _move.getLastActiveFrame() )
            return MovePhase::Active;
        return MovePhase::Recovery;
    }

    uint32 MoveTimeline::collectActiveHitboxes( vector<MoveHitbox>& outListHitbox ) const
    {
        outListHitbox.clear();
        if ( _bPlaying == SW_FALSE )
            return 0;
        for ( const MoveHitbox& hitbox : _move._listHitbox )
        {
            if ( hitbox._fromFrame <= _frame && _frame <= hitbox._toFrame )
                outListHitbox.push_back( hitbox );
        }
        return static_cast<uint32>( outListHitbox.size() );
    }

    bool MoveTimeline::canCancelInto( const MoveFrameData& move ) const
    {
        if ( _bPlaying == SW_FALSE )
            return false;
        for ( const MoveCancelWindow& window : _move._listCancel )
        {
            if ( _frame < window._fromFrame || _frame > window._toFrame )
                continue;
            if ( window._bOnHitOnly == SW_TRUE && _bContact == SW_FALSE )
                continue;
            if ( window.canCancelInto( move ) )
                return true;
        }
        return false;
    }

    int32 MoveTimeline::computeFrameAdvantage( bool bOnBlock ) const
    {
        const int32 stun = bOnBlock ? _move._blockstun : _move._hitstun;
        return stun - ( _move.getTotalFrames() - _frame );
    }

    void MoveTimeline::serializeState( StateIO& io, const MoveCatalog* pCatalog )
    {
        uint8 bPlaying = _bPlaying;
        io.flag( bPlaying );
        if ( io.isOk() == false )
            return;
        if ( bPlaying == SW_FALSE )
        {
            if ( io.isReading() )
                cancel();
            return;
        }
        hashed_string moveID           = _move._id;
        int32         frame            = _frame;
        int32         hitstopRemaining = _hitStop.getRemaining();
        uint8         bContact         = _bContact;
        uint8         bBlocked         = _bBlocked;
        io.value( moveID );
        io.value( frame );
        io.value( hitstopRemaining );
        io.flag( bContact );
        io.flag( bBlocked );
        if ( io.isReading() && io.isOk() )
        {
            const MoveFrameData* pMove = pCatalog->find( moveID );
            io.validate( pMove != nullptr && restoreState( *pMove, frame, hitstopRemaining, bContact == SW_TRUE, bBlocked == SW_TRUE ) );
        }
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MoveCatalog>::load`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MoveCatalog, MoveCatalog, SW_GAME_API, MoveCatalog::kAssetType.withLoader( AssetTypeLoader::of<MoveCatalog>( MemoryTag::Game ) ) );
} // namespace sw
