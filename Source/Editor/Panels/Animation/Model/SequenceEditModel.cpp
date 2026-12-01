#include "pch.h"

#include "Editor/Panels/Animation/Model/SequenceEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct SequenceEditModelInternal
        {
            /** @brief 새 항목의 길이(프레임)입니다. 타임라인이 더 짧으면 타임라인 끝까지입니다. */
            static constexpr int32 kNewItemFrameLength = 10;
            /** @brief 항목 번호를 돌려주는 명령이 "만들지 않았다" 를 알리는 값입니다. */

            /** @brief 목록에 @p name 이 있으면 true 입니다(항목 · 트랙은 둘 다 `_name` 을 듭니다). */
            template <typename TEntry>
            [[nodiscard]] static bool isNameTaken( const vector<TEntry>& listEntry, string_view name )
            {
                return VectorUtil::containsIf( listEntry, [name]( const TEntry& entry )
                { return name == entry._name; } );
            }

            /** @brief 목록에 없는 `<prefix> <번호>` 입니다. 번호는 목록 길이에서 시작합니다 — 지운 뒤 더해도 남은 것과 겹치지 않습니다. */
            template <typename TEntry>
            [[nodiscard]] static string makeNumberedName( const vector<TEntry>& listEntry, string_view prefix )
            {
                size_t                                   number = listEntry.size();
                StringBuilder<constant::buffer::kMax256> nameBuilder2;
                nameBuilder2.appendFormat( "%# %#", prefix, number );
                string name{ nameBuilder2.view() };
                while ( isNameTaken( listEntry, name ) )
                {
                    ++number;
                    StringBuilder<constant::buffer::kMax256> nameBuilder;
                    nameBuilder.appendFormat( "%# %#", prefix, number );
                    name = string( nameBuilder.view() );
                }
                return name;
            }

            /** @brief 값 칸의 표시 배율입니다(회전은 라디안 → 도). */
            [[nodiscard]] static float32 getChannelDisplayScale( const SequenceKeyTrack& track, uint32 channelIndex )
            {
                return SequenceEditModel::isRotationChannel( track, channelIndex ) ? MathUtil::kRadianToDegree : 1.0f;
            }

            /** @brief 트랙 종류의 새 이름 머리입니다(종류 표의 줄). */
            [[nodiscard]] static const utf8* getTrackNamePrefix( SequenceTrackKind kind )
            {
                const SequenceTrackKindInfo* pInfo = SequenceAsset::findTrackKindInfo( kind );
                return pInfo != nullptr ? pInfo->_pNamePrefix : "Track";
            }

            /** @brief 목록에서 @p fromIndex 를 @p toIndex 로 옮긴 뒤 번호 @p index 가 가리킬 새 번호입니다(-1 은 그대로). */
            [[nodiscard]] static int32 remapMovedIndex( int32 index, int32 fromIndex, int32 toIndex )
            {
                if ( index < 0 )
                    return index;
                if ( index == fromIndex )
                    return toIndex;
                if ( fromIndex < toIndex && index > fromIndex && index <= toIndex )
                    return index - 1;
                if ( toIndex < fromIndex && index >= toIndex && index < fromIndex )
                    return index + 1;
                return index;
            }

            /** @brief 채널 @p channel 의 @p frame 자리에 키 @p key 를 놓습니다(그 자리의 키는 덮는다). 시각은 @p frame 으로 바꾼다. */
            static void placeChannelKey( FloatCurve& channel, float32 frame, const FloatCurveKey& key )
            {
                FloatCurveKey placed = key;
                placed._time         = frame;
                bool bReplaced       = false;
                for ( FloatCurveKey& existing : channel._listKey )
                {
                    if ( MathUtil::abs( existing._time - frame ) < kSequenceKeyFrameTolerance )
                    {
                        existing  = placed;
                        bReplaced = true;
                        break;
                    }
                }
                if ( bReplaced == false )
                    channel._listKey.push_back( placed );
                channel.sortAndComputeAutoTangents();
            }

            /** @brief 두 키 프레임이 같은 키인지입니다(반 프레임 안). */
            [[nodiscard]] static bool isSameKeyFrame( float32 left, float32 right )
            {
                return MathUtil::abs( left - right ) < kSequenceKeyFrameTolerance;
            }
        };
    } // namespace

    SequenceEditModel::SequenceEditModel()
        : _asset{}
        , _itemEdit{}
        , _curveTrack{ -1 }
        , _curveChannel{ 0 }
        , _note{ "Cinematic notes (not a clip track)." }
        , _itemSelection{}
        , _trackSelection{}
        , _selectedBinding{ kSequenceNoBinding }
        , _listSelectedKey{}
        , _listCopiedKey{}
        , _copiedItem{}
        , _viewFirstFrame{ 0 }
        , _viewFrameSpan{ 0 }
        , _bItemDraft{ SW_FALSE }
        , _bItemCopied{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void SequenceEditModel::restoreAsset( const SequenceAsset& asset )
    {
        _asset = asset;
        _itemSelection.clamp( _asset._listItem.size() );
        _trackSelection.clamp( _asset._listTrack.size() );
        if ( _curveTrack >= static_cast<int32>( _asset._listTrack.size() ) )
            _curveTrack = -1;
        if ( _asset.findBinding( _selectedBinding ) == nullptr )
            _selectedBinding = _asset._listBinding.empty() ? kSequenceNoBinding : _asset._listBinding[0]._id;
        // 고른 키는 지금 문서의 프레임을 가리킨다 — 되돌린 문서에는 없을 수 있다.
        _listSelectedKey.clear();
    }

    void SequenceEditModel::resetSelection()
    {
        _itemSelection.clear();
        _trackSelection.select( _asset._listTrack.empty() ? ListSelection::kNone : 0 );
        _curveTrack      = -1;
        _selectedBinding = _asset._listBinding.empty() ? kSequenceNoBinding : _asset._listBinding[0]._id;
        _bItemDraft      = SW_FALSE;
        _listSelectedKey.clear();
        fitView(); // 새 문서는 전체를 본다
    }

    ToolAssetLoadResult SequenceEditModel::readDocument( string_view path, SequenceAsset& outStaged, string& outStatus ) const
    {
        return EditorToolAssetCommands::loadToolDocument( outStaged, path, &outStatus ); // 없는 파일은 빈 시퀀스(새 문서)다
    }

    void SequenceEditModel::applyDocument( string_view /*path*/, SequenceAsset&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _note  = std::move( staged._note );
        _asset = std::move( staged );
        resetSelection();
    }

    uint32 SequenceEditModel::applyAddBinding( string_view name )
    {
        if ( name.empty() )
            return kSequenceNoBinding;
        _selectedBinding = _asset.addBinding( name );
        return _selectedBinding;
    }

    bool SequenceEditModel::applyRenameBinding( uint32 bindingID, string_view name )
    {
        if ( name.empty() )
            return false;
        for ( SequenceBinding& binding : _asset._listBinding )
        {
            if ( binding._id != bindingID )
                continue;
            binding._name = string{ name };
            return true;
        }
        return false;
    }

    bool SequenceEditModel::applyRemoveBinding( uint32 bindingID )
    {
        if ( _asset.findBinding( bindingID ) == nullptr || _asset.countBindingUses( bindingID ) > 0 )
            return false;
        (void)VectorUtil::removeIf( _asset._listBinding, [bindingID]( const SequenceBinding& binding )
        { return binding._id == bindingID; } );
        if ( _selectedBinding == bindingID )
            _selectedBinding = _asset._listBinding.empty() ? kSequenceNoBinding : _asset._listBinding[0]._id;
        return true;
    }

    bool SequenceEditModel::isItemAcceptable( const SequenceTrackItem& item ) const
    {
        if ( item.findFieldIssue() != SequenceItemFieldIssue::None )
            return false;
        return item._binding == kSequenceNoBinding || _asset.findBinding( item._binding ) != nullptr;
    }

    optional<int32> SequenceEditModel::addItem( SequenceItemKind kind, string_view kindName )
    {
        _bItemDraft                       = SW_FALSE;
        const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( kind );
        if ( pInfo == nullptr )
            return nullopt;
        SequenceTrackItem item{};
        item._kind    = kind;
        item._start   = _asset._frameMin;
        item._end     = MathUtil::min( _asset._frameMin + SequenceEditModelInternal::kNewItemFrameLength, _asset._frameMax );
        item._color   = pInfo->_defaultColor;
        item._name    = SequenceEditModelInternal::makeNumberedName( _asset._listItem, kindName );
        item._binding = pInfo->allowsField( SequenceItemField::Binding ) ? _selectedBinding : kSequenceNoBinding;
        // 스폰은 바인딩 하나를 혼자 채운다 — 이미 스폰하는 바인딩이면 초안에서 다른 바인딩을 고른다.
        if ( pInfo->_bSpawns && _asset.findSpawnItem( item._binding ) != nullptr )
            item._binding = kSequenceNoBinding;
        if ( isItemAcceptable( item ) == false )
        {
            _itemEdit   = std::move( item );
            _bItemDraft = SW_TRUE;
            return nullopt;
        }
        _asset._listItem.push_back( std::move( item ) );
        return static_cast<int32>( _asset._listItem.size() ) - 1;
    }

    bool SequenceEditModel::isDraftingItem() const
    {
        return _bItemDraft == SW_TRUE;
    }

    optional<int32> SequenceEditModel::applyCommitItemDraft()
    {
        if ( isDraftingItem() == false || isItemAcceptable( _itemEdit ) == false )
            return nullopt;
        _asset._listItem.push_back( _itemEdit );
        _bItemDraft = SW_FALSE;
        _itemSelection.select( static_cast<int32>( _asset._listItem.size() ) - 1 );
        return _itemSelection.get();
    }

    void SequenceEditModel::cancelItemDraft()
    {
        _bItemDraft = SW_FALSE;
    }

    bool SequenceEditModel::hasEditedItem() const
    {
        return isDraftingItem() || hasSelectedItem();
    }

    void SequenceEditModel::syncItemEdit()
    {
        if ( isDraftingItem() == false && hasSelectedItem() )
            _itemEdit = _asset._listItem[static_cast<size_t>( _itemSelection.get() )];
    }

    bool SequenceEditModel::applyCommitItemEdit()
    {
        if ( isDraftingItem() || hasSelectedItem() == false )
            return false;
        SequenceTrackItem& item      = _asset._listItem[static_cast<size_t>( _itemSelection.get() )];
        SequenceTrackItem  candidate = item;
        candidate._name              = _itemEdit._name;
        candidate._binding           = _itemEdit._binding;
        // 글 칸은 종류 표의 칸 목록 그대로 옮긴다(칸을 하나 더해도 여기를 고치지 않는다).
        for ( uint32 fieldIndex = 0; fieldIndex < static_cast<uint32>( SequenceItemField::Count ); ++fieldIndex )
        {
            const SequenceItemField field = static_cast<SequenceItemField>( fieldIndex );
            (void)candidate.setFieldText( field, _itemEdit.getFieldText( field ) ); // 사본의 값은 이미 받아들인 값이다. 바인딩은 위에서 옮겼다
        }
        const SequenceTrackItem* pSpawnOwner = _asset.findSpawnItem( candidate._binding );
        const bool               bSpawnClash = pSpawnOwner != nullptr && pSpawnOwner != &item && SequenceAsset::findItemKindInfo( candidate._kind )->_bSpawns;
        if ( isItemAcceptable( candidate ) == false || bSpawnClash )
        {
            _itemEdit = item;
            return false;
        }
        item = std::move( candidate );
        return true;
    }

    bool SequenceEditModel::removeItem( int32 itemIndex )
    {
        if ( itemIndex < 0 || itemIndex >= static_cast<int32>( _asset._listItem.size() ) )
            return false;
        _asset._listItem.erase( _asset._listItem.begin() + itemIndex );
        _itemSelection.onErased( itemIndex );
        return true;
    }

    expected<int32> SequenceEditModel::duplicateItem( int32 itemIndex )
    {
        if ( itemIndex < 0 || itemIndex >= static_cast<int32>( _asset._listItem.size() ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the item index is out of range" } );
        SequenceTrackItem           copy  = _asset._listItem[static_cast<size_t>( itemIndex )];
        const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( copy._kind );
        if ( pInfo != nullptr && pInfo->_bSpawns )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a spawn item cannot be duplicated" } ); // 두 스폰이 한 바인딩을 채우면 파일이 읽히지 않는다
        copy._name += " Copy";
        if ( SequenceEditModelInternal::isNameTaken( _asset._listItem, copy._name ) )
            copy._name = SequenceEditModelInternal::makeNumberedName( _asset._listItem, copy._name );
        _asset._listItem.push_back( std::move( copy ) );
        return static_cast<int32>( _asset._listItem.size() ) - 1;
    }

    void SequenceEditModel::collectCutLane( vector<int32>& outListItemIndex ) const
    {
        outListItemIndex.clear();
        for ( int32 itemIndex = 0; itemIndex < static_cast<int32>( _asset._listItem.size() ); ++itemIndex )
        {
            const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( _asset._listItem[static_cast<size_t>( itemIndex )]._kind );
            if ( pInfo != nullptr && pInfo->_bCutsCamera )
                outListItemIndex.push_back( itemIndex );
        }
        VectorUtil::sort<SortStability::Stable>( outListItemIndex, [this]( int32 left, int32 right )
        { return _asset._listItem[static_cast<size_t>( left )]._start < _asset._listItem[static_cast<size_t>( right )]._start; } );
    }

    expected<int32> SequenceEditModel::applyAddCameraCut( int32 frame )
    {
        const bool bInvalid = _asset.findBinding( _selectedBinding ) == nullptr || frame < _asset._frameMin || frame > _asset._frameMax;
        if ( bInvalid )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no binding is selected or the frame is outside the timeline" } );
        vector<int32> listCut;
        collectCutLane( listCut );
        // 거절은 문서를 고치기 전에 한다 — 겹친 컷(파일에서 온 항목)이 있으면 앞 컷을 줄인 뒤에 거절해 되돌리기 없는 편집이 남았다.
        for ( const int32 cutIndex : listCut )
        {
            if ( _asset._listItem[static_cast<size_t>( cutIndex )]._start == frame )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a cut already starts at this frame" } ); // 둘이 같은 프레임에서 시작할 수 없다
        }
        int32 end = _asset._frameMax;
        for ( const int32 cutIndex : listCut )
        {
            SequenceTrackItem& cut = _asset._listItem[static_cast<size_t>( cutIndex )];
            if ( cut._start > frame )
            {
                end = MathUtil::min( end, cut._start - 1 );
                continue;
            }
            // 이 프레임을 덮던 컷은 여기 앞에서 끝난다.
            if ( frame <= cut._end )
                cut._end = frame - 1;
        }
        SequenceTrackItem item{};
        item._kind    = SequenceItemKind::CameraCut;
        item._binding = _selectedBinding;
        item._start   = frame;
        item._end     = MathUtil::max( end, frame );
        item._color   = SequenceAsset::findItemKindInfo( SequenceItemKind::CameraCut )->_defaultColor;
        item._name    = SequenceEditModelInternal::makeNumberedName( _asset._listItem, "Cut" );
        _asset._listItem.push_back( std::move( item ) );
        _itemSelection.select( static_cast<int32>( _asset._listItem.size() ) - 1 );
        return _itemSelection.get();
    }

    bool SequenceEditModel::applyAddTrack( SequenceTrackKind kind )
    {
        if ( _asset.findBinding( _selectedBinding ) == nullptr || SequenceKeyTrack::getChannelCount( kind ) == 0 )
            return false;
        SequenceKeyTrack track{};
        track._kind    = kind;
        track._binding = _selectedBinding;
        track._name    = SequenceEditModelInternal::makeNumberedName( _asset._listTrack, SequenceEditModelInternal::getTrackNamePrefix( kind ) );
        track.fitChannelsToKind();
        _asset._listTrack.push_back( std::move( track ) );
        _trackSelection.select( static_cast<int32>( _asset._listTrack.size() ) - 1 );
        return true;
    }

    bool SequenceEditModel::applyRemoveSelectedTrack()
    {
        if ( findSelectedTrack() == nullptr )
            return false;
        _asset._listTrack.erase( _asset._listTrack.begin() + _trackSelection.get() );
        _trackSelection.clear();
        _curveTrack = -1;
        _listSelectedKey.clear(); // 트랙 번호가 당겨졌다
        return true;
    }

    SequenceKeyTrack* SequenceEditModel::findSelectedTrack()
    {
        return _trackSelection.isIn( _asset._listTrack.size() ) ? &_asset._listTrack[static_cast<size_t>( _trackSelection.get() )] : nullptr;
    }

    const SequenceKeyTrack* SequenceEditModel::findSelectedTrack() const
    {
        return _trackSelection.isIn( _asset._listTrack.size() ) ? &_asset._listTrack[static_cast<size_t>( _trackSelection.get() )] : nullptr;
    }

    SequenceKeyTrack* SequenceEditModel::findCurveTrack()
    {
        const bool bValid = 0 <= _curveTrack && _curveTrack < static_cast<int32>( _asset._listTrack.size() );
        return bValid ? &_asset._listTrack[static_cast<size_t>( _curveTrack )] : nullptr;
    }

    FloatCurve* SequenceEditModel::findCurveChannel()
    {
        SequenceKeyTrack* pTrack = findCurveTrack();
        if ( pTrack == nullptr || _curveChannel < 0 || _curveChannel >= static_cast<int32>( pTrack->_listChannel.size() ) )
            return nullptr;
        return &pTrack->_listChannel[static_cast<size_t>( _curveChannel )];
    }

    void SequenceEditModel::selectKey( int32 trackIndex, float32 frame, SelectionMode mode )
    {
        auto       itFound   = std::find_if( _listSelectedKey.begin(), _listSelectedKey.end(), [trackIndex, frame]( const SequenceKeyRef& key )
                { return key._track == trackIndex && SequenceEditModelInternal::isSameKeyFrame( key._frame, frame ); } );
        const bool bSelected = itFound != _listSelectedKey.end();
        switch ( mode )
        {
            case SelectionMode::Replace:
                // 고른 키를 다시 누르면 다중 선택을 지킨다(끌기 시작) — 고르지 않은 키를 누르면 그 키만 고른다.
                if ( bSelected == false )
                {
                    _listSelectedKey.clear();
                    _listSelectedKey.push_back( SequenceKeyRef{ trackIndex, frame } );
                }
                return;
            case SelectionMode::Remove:
                if ( bSelected )
                    _listSelectedKey.erase( itFound );
                return;
            case SelectionMode::Toggle:
                if ( bSelected )
                    _listSelectedKey.erase( itFound );
                else
                    _listSelectedKey.push_back( SequenceKeyRef{ trackIndex, frame } );
                return;
            case SelectionMode::Add:
            case SelectionMode::Extend:
            case SelectionMode::ExtendAdd: // 키 선택은 트랙을 건너 순서가 없어 범위가 없다 — 더한다
                if ( bSelected == false )
                    _listSelectedKey.push_back( SequenceKeyRef{ trackIndex, frame } );
                return;
        }
    }

    bool SequenceEditModel::isKeySelected( int32 trackIndex, float32 frame ) const
    {
        for ( const SequenceKeyRef& key : _listSelectedKey )
        {
            if ( key._track == trackIndex && SequenceEditModelInternal::isSameKeyFrame( key._frame, frame ) )
                return true;
        }
        return false;
    }

    bool SequenceEditModel::applyMoveSelectedKeys( int32 frameDelta )
    {
        if ( frameDelta == 0 || _listSelectedKey.empty() )
            return false;
        const float32 delta = static_cast<float32>( frameDelta );
        for ( const SequenceKeyRef& key : _listSelectedKey )
        {
            const float32 target   = MathUtil::round( key._frame + delta );
            const bool    bOutside = key._track < 0 || key._track >= static_cast<int32>( _asset._listTrack.size() ) || target < static_cast<float32>( _asset._frameMin ) ||
                                  target > static_cast<float32>( _asset._frameMax );
            if ( bOutside )
                return false;
        }
        // 옮기는 쪽 끝부터 — 앞의 키가 아직 옮기지 않은 고른 키를 덮지 않는다.
        VectorUtil::sort( _listSelectedKey, [frameDelta]( const SequenceKeyRef& left, const SequenceKeyRef& right )
        { return frameDelta > 0 ? left._frame > right._frame : left._frame < right._frame; } );
        bool bMoved = false;
        for ( SequenceKeyRef& key : _listSelectedKey )
        {
            const float32 target = MathUtil::round( key._frame + delta );
            bMoved               = _asset._listTrack[static_cast<size_t>( key._track )].moveKeysAt( key._frame, target ) || bMoved;
            key._frame           = target;
        }
        return bMoved;
    }

    uint32 SequenceEditModel::applyRemoveSelectedKeys()
    {
        uint32 removedCount = 0;
        for ( const SequenceKeyRef& key : _listSelectedKey )
        {
            const bool bValidTrack = 0 <= key._track && key._track < static_cast<int32>( _asset._listTrack.size() );
            if ( bValidTrack && _asset._listTrack[static_cast<size_t>( key._track )].removeKeysAt( key._frame ) )
                ++removedCount;
        }
        _listSelectedKey.clear();
        return removedCount;
    }

    optional<int32> SequenceEditModel::findPreviousKeyFrame( const vector<float32>& listKeyFrame, int32 frame ) const
    {
        const float32 limit = static_cast<float32>( frame ) - kSequenceKeyFrameTolerance;
        for ( auto it = listKeyFrame.rbegin(); it != listKeyFrame.rend(); ++it )
        {
            if ( *it >= limit )
                continue;
            const optional<int32> timelineFrame = findTimelineFrame( *it );
            if ( timelineFrame.has_value() )
                return timelineFrame;
        }
        return nullopt;
    }

    optional<int32> SequenceEditModel::findNextKeyFrame( const vector<float32>& listKeyFrame, int32 frame ) const
    {
        const float32 limit = static_cast<float32>( frame ) + kSequenceKeyFrameTolerance;
        for ( const float32 keyFrame : listKeyFrame )
        {
            if ( keyFrame <= limit )
                continue;
            const optional<int32> timelineFrame = findTimelineFrame( keyFrame );
            if ( timelineFrame.has_value() )
                return timelineFrame;
        }
        return nullopt;
    }

    int32 SequenceEditModel::findFrameAtRatio( float32 ratio ) const
    {
        const float32 clamped = MathUtil::clamp( ratio, 0.0f, 1.0f );
        return getViewFirstFrame() + static_cast<int32>( MathUtil::round( clamped * static_cast<float32>( getViewFrameSpan() ) ) );
    }

    float32 SequenceEditModel::computeRatioAtFrame( float32 frame ) const
    {
        return ( frame - static_cast<float32>( getViewFirstFrame() ) ) / static_cast<float32>( getViewFrameSpan() );
    }

    int32 SequenceEditModel::computeFrameDelta( float32 pixelDelta, float32 stripWidth ) const
    {
        if ( stripWidth <= 0.0f )
            return 0;
        return static_cast<int32>( MathUtil::round( pixelDelta / stripWidth * static_cast<float32>( getViewFrameSpan() ) ) );
    }

    int32 SequenceEditModel::getViewFrameSpan() const
    {
        const int32 timelineSpan = getFrameSpan();
        if ( isViewFitted() )
            return timelineSpan;
        return MathUtil::clamp( _viewFrameSpan, MathUtil::min( kMinViewFrameSpan, timelineSpan ), timelineSpan );
    }

    int32 SequenceEditModel::getViewFirstFrame() const
    {
        if ( isViewFitted() )
            return _asset._frameMin;
        // 타임라인이 줄어도(되돌리기 · 다른 문서) 보이는 범위가 타임라인 밖을 가리키지 않는다.
        return MathUtil::clamp( _viewFirstFrame, _asset._frameMin, _asset._frameMin + getFrameSpan() - getViewFrameSpan() );
    }

    void SequenceEditModel::zoomView( float32 factor, float32 anchorRatio )
    {
        if ( factor <= 0.0f )
            return;
        const int32   oldSpan     = getViewFrameSpan();
        const float32 anchor      = MathUtil::clamp( anchorRatio, 0.0f, 1.0f );
        const float32 anchorFrame = static_cast<float32>( getViewFirstFrame() ) + anchor * static_cast<float32>( oldSpan );
        const int32   timeline    = getFrameSpan();
        const int32   scaled      = static_cast<int32>( MathUtil::round( static_cast<float32>( oldSpan ) * factor ) );
        const int32   newSpan     = MathUtil::clamp( scaled, MathUtil::min( kMinViewFrameSpan, timeline ), timeline );
        if ( newSpan >= timeline )
        {
            fitView();
            return;
        }
        _viewFrameSpan  = newSpan;
        _viewFirstFrame = static_cast<int32>( MathUtil::round( anchorFrame - anchor * static_cast<float32>( newSpan ) ) );
        _viewFirstFrame = getViewFirstFrame(); // 타임라인 안으로 자른 값을 남긴다
    }

    void SequenceEditModel::scrollView( int32 frameDelta )
    {
        setViewFirstFrame( getViewFirstFrame() + frameDelta );
    }

    void SequenceEditModel::setViewFirstFrame( int32 frame )
    {
        if ( isViewFitted() )
            return;
        _viewFirstFrame = frame;
        _viewFirstFrame = getViewFirstFrame();
    }

    expected<int32> SequenceEditModel::applySplitCameraCut( int32 frame )
    {
        for ( int32 itemIndex = 0; itemIndex < static_cast<int32>( _asset._listItem.size() ); ++itemIndex )
        {
            SequenceTrackItem&          cut   = _asset._listItem[static_cast<size_t>( itemIndex )];
            const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( cut._kind );
            const bool                  bHit  = pInfo != nullptr && pInfo->_bCutsCamera && cut._start < frame && frame <= cut._end;
            if ( bHit == false )
                continue;
            SequenceTrackItem tail = cut;
            tail._start            = frame;
            tail._name             = SequenceEditModelInternal::makeNumberedName( _asset._listItem, "Cut" );
            cut._end               = frame - 1;
            _asset._listItem.push_back( std::move( tail ) );
            _itemSelection.select( static_cast<int32>( _asset._listItem.size() ) - 1 );
            return _itemSelection.get();
        }
        return unexpected( Error{ ErrorKind::InvalidArgument, "no cut covers the frame past its first frame" } );
    }

    bool SequenceEditModel::applyRemoveCameraCut( int32 itemIndex )
    {
        const bool bInRange = 0 <= itemIndex && itemIndex < static_cast<int32>( _asset._listItem.size() );
        if ( bInRange == false )
            return false;
        const SequenceTrackItem     removed = _asset._listItem[static_cast<size_t>( itemIndex )];
        const SequenceItemKindInfo* pInfo   = SequenceAsset::findItemKindInfo( removed._kind );
        if ( pInfo == nullptr || pInfo->_bCutsCamera == false )
            return false;
        // 바로 앞에 붙어 있던 컷이 빈 자리를 덮는다 — 앞 컷이 없으면(첫 컷) 다음 컷이 앞으로 늘지 않는다(그 구간은 게임 카메라다).
        vector<int32> listCut;
        collectCutLane( listCut );
        for ( const int32 cutIndex : listCut )
        {
            SequenceTrackItem& cut = _asset._listItem[static_cast<size_t>( cutIndex )];
            if ( cutIndex != itemIndex && cut._end == removed._start - 1 )
                cut._end = removed._end;
        }
        return removeItem( itemIndex );
    }

    bool SequenceEditModel::applySetCutCamera( int32 itemIndex, uint32 bindingID )
    {
        const bool bInRange = 0 <= itemIndex && itemIndex < static_cast<int32>( _asset._listItem.size() );
        if ( bInRange == false || _asset.findBinding( bindingID ) == nullptr )
            return false;
        SequenceTrackItem&          cut   = _asset._listItem[static_cast<size_t>( itemIndex )];
        const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( cut._kind );
        if ( pInfo == nullptr || pInfo->_bCutsCamera == false )
            return false;
        cut._binding = bindingID;
        return true;
    }

    bool SequenceEditModel::applyMoveTrack( int32 fromIndex, int32 toIndex )
    {
        const int32 count  = static_cast<int32>( _asset._listTrack.size() );
        const bool  bValid = 0 <= fromIndex && fromIndex < count && 0 <= toIndex && toIndex < count && fromIndex != toIndex;
        if ( bValid == false )
            return false;
        SequenceKeyTrack moved = std::move( _asset._listTrack[static_cast<size_t>( fromIndex )] );
        _asset._listTrack.erase( _asset._listTrack.begin() + fromIndex );
        _asset._listTrack.insert( _asset._listTrack.begin() + toIndex, std::move( moved ) );
        _trackSelection.select( SequenceEditModelInternal::remapMovedIndex( _trackSelection.get(), fromIndex, toIndex ) );
        _curveTrack = SequenceEditModelInternal::remapMovedIndex( _curveTrack, fromIndex, toIndex );
        for ( SequenceKeyRef& key : _listSelectedKey )
        {
            key._track = SequenceEditModelInternal::remapMovedIndex( key._track, fromIndex, toIndex );
        }
        return true;
    }

    SequenceTrackIssue SequenceEditModel::findTrackIssue( int32 trackIndex ) const
    {
        const bool bInRange = 0 <= trackIndex && trackIndex < static_cast<int32>( _asset._listTrack.size() );
        if ( bInRange == false )
            return SequenceTrackIssue::None;
        const SequenceKeyTrack&      track = _asset._listTrack[static_cast<size_t>( trackIndex )];
        const SequenceTrackKindInfo* pInfo = SequenceAsset::findTrackKindInfo( track._kind );
        // 파일 읽기(`SequenceAsset::validateFile`)가 거절하는 것부터 — 저장하면 다시 열리지 않는다.
        if ( pInfo == nullptr )
            return SequenceTrackIssue::UnknownKind;
        if ( track._listChannel.size() != pInfo->_channelCount )
            return SequenceTrackIssue::ChannelCount;
        if ( _asset.findBinding( track._binding ) == nullptr )
            return SequenceTrackIssue::MissingBinding;
        if ( pInfo->_bUsesPropertyPath && track._propertyPath.empty() )
            return SequenceTrackIssue::MissingPropertyPath;
        for ( const FloatCurve& channel : track._listChannel )
        {
            for ( const FloatCurveKey& key : channel._listKey )
            {
                if ( findTimelineFrame( key._time ).has_value() == false )
                    return SequenceTrackIssue::KeysOutsideTimeline;
            }
        }
        return SequenceTrackIssue::None;
    }

    uint32 SequenceEditModel::countTrackIssues() const
    {
        uint32 count = 0;
        for ( int32 trackIndex = 0; trackIndex < static_cast<int32>( _asset._listTrack.size() ); ++trackIndex )
        {
            if ( findTrackIssue( trackIndex ) != SequenceTrackIssue::None )
                ++count;
        }
        return count;
    }

    uint32 SequenceEditModel::copySelectedKeys()
    {
        if ( _listSelectedKey.empty() )
            return 0;
        int32 topTrack   = _listSelectedKey[0]._track;
        int32 firstFrame = static_cast<int32>( MathUtil::round( _listSelectedKey[0]._frame ) );
        for ( const SequenceKeyRef& key : _listSelectedKey )
        {
            topTrack   = MathUtil::min( topTrack, key._track );
            firstFrame = MathUtil::min( firstFrame, static_cast<int32>( MathUtil::round( key._frame ) ) );
        }
        _listCopiedKey.clear();
        for ( const SequenceKeyRef& key : _listSelectedKey )
        {
            const bool bValidTrack = 0 <= key._track && key._track < static_cast<int32>( _asset._listTrack.size() );
            if ( bValidTrack == false )
                continue;
            const SequenceKeyTrack& track = _asset._listTrack[static_cast<size_t>( key._track )];
            SequenceCopiedKey       copied{};
            copied._trackOffset  = key._track - topTrack;
            copied._frameOffset  = static_cast<int32>( MathUtil::round( key._frame ) ) - firstFrame;
            copied._channelCount = static_cast<uint32>( track._listChannel.size() );
            for ( uint32 channelIndex = 0; channelIndex < copied._channelCount && channelIndex < kSequenceMaxChannelCount; ++channelIndex )
            {
                const optional<uint32> keyIndex = track.findChannelKey( channelIndex, key._frame );
                if ( keyIndex.has_value() == false )
                    continue;
                copied._arrChannelKey[channelIndex] = track._listChannel[channelIndex]._listKey[*keyIndex];
                copied._channelMask |= 1u << channelIndex;
            }
            if ( copied._channelMask != 0 )
                _listCopiedKey.push_back( copied );
        }
        return static_cast<uint32>( _listCopiedKey.size() );
    }

    uint32 SequenceEditModel::applyPasteKeys( int32 frame )
    {
        if ( findSelectedTrack() == nullptr || _listCopiedKey.empty() )
            return 0;
        _listSelectedKey.clear();
        uint32 pastedCount = 0;
        for ( const SequenceCopiedKey& copied : _listCopiedKey )
        {
            const int32 trackIndex = _trackSelection.get() + copied._trackOffset;
            const int32 target     = frame + copied._frameOffset;
            const bool  bTrack     = trackIndex < static_cast<int32>( _asset._listTrack.size() );
            if ( bTrack == false || findTimelineFrame( static_cast<float32>( target ) ).has_value() == false )
                continue;
            SequenceKeyTrack& track = _asset._listTrack[static_cast<size_t>( trackIndex )];
            if ( track._listChannel.size() != copied._channelCount )
                continue; // 채널 수가 다른 종류에 붙이면 값의 뜻이 바뀐다(이동 X 가 화각이 된다)
            for ( uint32 channelIndex = 0; channelIndex < copied._channelCount && channelIndex < kSequenceMaxChannelCount; ++channelIndex )
            {
                if ( ( copied._channelMask & ( 1u << channelIndex ) ) != 0 )
                    SequenceEditModelInternal::placeChannelKey( track._listChannel[channelIndex], static_cast<float32>( target ), copied._arrChannelKey[channelIndex] );
            }
            _listSelectedKey.push_back( SequenceKeyRef{ trackIndex, static_cast<float32>( target ) } );
            ++pastedCount;
        }
        return pastedCount;
    }

    bool SequenceEditModel::copySelectedItem()
    {
        if ( hasSelectedItem() == false )
            return false;
        _copiedItem  = _asset._listItem[static_cast<size_t>( _itemSelection.get() )];
        _bItemCopied = SW_TRUE;
        return true;
    }

    expected<int32> SequenceEditModel::applyPasteItem( int32 frame )
    {
        const bool bOutside = frame < _asset._frameMin || frame > _asset._frameMax;
        if ( hasCopiedItem() == false || bOutside )
            return unexpected( Error{ ErrorKind::InvalidArgument, "nothing is copied or the frame is outside the timeline" } );
        const SequenceItemKindInfo* pInfo = SequenceAsset::findItemKindInfo( _copiedItem._kind );
        if ( pInfo == nullptr || pInfo->_bSpawns )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a spawn item cannot be pasted" } ); // 두 스폰이 한 바인딩을 채우면 파일이 읽히지 않는다(`duplicateItem` 과 같다)
        SequenceTrackItem pasted = _copiedItem;
        const int32       length = pasted._end - pasted._start;
        pasted._start            = frame;
        pasted._end              = MathUtil::min( frame + length, _asset._frameMax );
        if ( SequenceEditModelInternal::isNameTaken( _asset._listItem, pasted._name ) )
            pasted._name = SequenceEditModelInternal::makeNumberedName( _asset._listItem, pasted._name );
        if ( isItemAcceptable( pasted ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the copied item no longer fits the sequence" } ); // 복사한 뒤 바인딩을 지웠으면 대상이 없다
        _asset._listItem.push_back( std::move( pasted ) );
        _itemSelection.select( static_cast<int32>( _asset._listItem.size() ) - 1 );
        return _itemSelection.get();
    }

    bool SequenceEditModel::isRotationChannel( const SequenceKeyTrack& track, uint32 channelIndex )
    {
        const bool bTransformRotation = track._kind == SequenceTrackKind::Transform && channelIndex >= 3 && channelIndex < 6;
        const bool bLensFieldOfView   = track._kind == SequenceTrackKind::CameraLens && channelIndex == 0;
        return bTransformRotation || bLensFieldOfView;
    }

    float32 SequenceEditModel::computeChannelDisplayValue( const SequenceKeyTrack& track, uint32 channelIndex, float32 frame, float32 currentValue )
    {
        const optional<float32> keyedValue = track.evaluateChannel( channelIndex, frame );
        return ( keyedValue.has_value() ? *keyedValue : currentValue ) * SequenceEditModelInternal::getChannelDisplayScale( track, channelIndex );
    }

    bool SequenceEditModel::setChannelDisplayValue( SequenceKeyTrack& track, uint32 channelIndex, float32 frame, float32 displayValue )
    {
        return track.setChannelKey( channelIndex, frame, displayValue / SequenceEditModelInternal::getChannelDisplayScale( track, channelIndex ) );
    }

    optional<int32> SequenceEditModel::findTimelineFrame( float32 keyFrame ) const
    {
        // 비교는 실수로 한다 — 파일 · 커브 편집기의 키는 int32 밖일 수 있어 먼저 바꾸면 값이 깨진다.
        const float32 rounded      = MathUtil::round( keyFrame );
        const bool    bInsideRange = static_cast<float32>( _asset._frameMin ) <= rounded && rounded <= static_cast<float32>( _asset._frameMax );
        if ( bInsideRange == false )
            return nullopt;
        return static_cast<int32>( rounded );
    }

    int32 SequenceEditModel::getFrameSpan() const
    {
        return MathUtil::max( _asset._frameMax - _asset._frameMin, 1 );
    }

    const SequenceTrackItem* SequenceEditModel::findSelectedItem() const
    {
        return hasSelectedItem() ? &_asset._listItem[static_cast<size_t>( _itemSelection.get() )] : nullptr;
    }

    bool SequenceEditModel::hasSelectedItem() const
    {
        return _itemSelection.isIn( _asset._listItem.size() );
    }

    void SequenceEditModel::recordDocumentEdit( string_view label ) const
    {
        SW_ASSERT( _pEditRecorder != nullptr ); // 문서 패널이 만들 때 건다(`bindDocumentEditRecorder`)
        _pEditRecorder->notifyEdited( label );
    }

    // 편집 연산 — 본문이 바꿨으면 모델이 정한 되돌리기 이름으로 알린다(감사 E-16). View 는 연산만 부른다.
    uint32 SequenceEditModel::addBinding( string_view name )
    {
        const uint32 result = applyAddBinding( name );
        if ( result > 0 )
            recordDocumentEdit( "Add Sequence Binding" );
        return result;
    }

    bool SequenceEditModel::renameBinding( uint32 bindingID, string_view name )
    {
        if ( applyRenameBinding( bindingID, name ) == false )
            return false;
        recordDocumentEdit( "Rename Sequence Binding" );
        return true;
    }

    bool SequenceEditModel::removeBinding( uint32 bindingID )
    {
        if ( applyRemoveBinding( bindingID ) == false )
            return false;
        recordDocumentEdit( "Delete Sequence Binding" );
        return true;
    }

    optional<int32> SequenceEditModel::commitItemDraft()
    {
        auto result = applyCommitItemDraft();
        if ( result.has_value() )
            recordDocumentEdit( "Add Sequence Item" );
        return result;
    }

    bool SequenceEditModel::commitItemEdit()
    {
        if ( applyCommitItemEdit() == false )
            return false;
        recordDocumentEdit( "Edit Sequence Item" );
        return true;
    }

    expected<int32> SequenceEditModel::addCameraCut( int32 frame )
    {
        auto result = applyAddCameraCut( frame );
        if ( result.has_value() )
            recordDocumentEdit( "Add Camera Cut" );
        return result;
    }

    expected<int32> SequenceEditModel::splitCameraCut( int32 frame )
    {
        auto result = applySplitCameraCut( frame );
        if ( result.has_value() )
            recordDocumentEdit( "Split Camera Cut" );
        return result;
    }

    bool SequenceEditModel::removeCameraCut( int32 itemIndex )
    {
        if ( applyRemoveCameraCut( itemIndex ) == false )
            return false;
        recordDocumentEdit( "Delete Camera Cut" );
        return true;
    }

    bool SequenceEditModel::setCutCamera( int32 itemIndex, uint32 bindingID )
    {
        if ( applySetCutCamera( itemIndex, bindingID ) == false )
            return false;
        recordDocumentEdit( "Set Camera Cut Camera" );
        return true;
    }

    bool SequenceEditModel::addTrack( SequenceTrackKind kind )
    {
        if ( applyAddTrack( kind ) == false )
            return false;
        recordDocumentEdit( "Add Sequence Track" );
        return true;
    }

    bool SequenceEditModel::removeSelectedTrack()
    {
        if ( applyRemoveSelectedTrack() == false )
            return false;
        recordDocumentEdit( "Delete Sequence Track" );
        return true;
    }

    bool SequenceEditModel::moveTrack( int32 fromIndex, int32 toIndex )
    {
        if ( applyMoveTrack( fromIndex, toIndex ) == false )
            return false;
        recordDocumentEdit( "Move Sequence Track" );
        return true;
    }

    bool SequenceEditModel::moveSelectedKeys( int32 frameDelta )
    {
        if ( applyMoveSelectedKeys( frameDelta ) == false )
            return false;
        recordDocumentEdit( "Move Sequence Keys" );
        return true;
    }

    uint32 SequenceEditModel::removeSelectedKeys()
    {
        const uint32 result = applyRemoveSelectedKeys();
        if ( result > 0 )
            recordDocumentEdit( "Delete Sequence Keys" );
        return result;
    }

    uint32 SequenceEditModel::pasteKeys( int32 frame )
    {
        const uint32 result = applyPasteKeys( frame );
        if ( result > 0 )
            recordDocumentEdit( "Paste Sequence Keys" );
        return result;
    }

    expected<int32> SequenceEditModel::pasteItem( int32 frame )
    {
        auto result = applyPasteItem( frame );
        if ( result.has_value() )
            recordDocumentEdit( "Paste Sequence Item" );
        return result;
    }

    void SequenceEditModel::addKey( SequenceKeyTrack& track, float32 frame, const float32* pArrValue, uint32 valueCount )
    {
        track.setKey( frame, pArrValue, valueCount );
        recordDocumentEdit( "Add Sequence Key" );
    }

    bool SequenceEditModel::removeKeysAt( SequenceKeyTrack& track, float32 frame )
    {
        if ( track.removeKeysAt( frame ) == false )
            return false;
        clearKeySelection(); // 지운 키를 고른 채 두지 않는다
        recordDocumentEdit( "Delete Sequence Key" );
        return true;
    }

    bool SequenceEditModel::setChannelValue( SequenceKeyTrack& track, uint32 channelIndex, float32 frame, float32 displayValue )
    {
        if ( setChannelDisplayValue( track, channelIndex, frame, displayValue ) == false )
            return false;
        recordDocumentEdit( "Edit Sequence Key" );
        return true;
    }

    void SequenceEditModel::setCurveChannel( FloatCurve& inoutChannel, const FloatCurve& edited )
    {
        inoutChannel = edited;
        recordDocumentEdit( "Edit Sequence Curve" );
    }
} // namespace sw::editor
