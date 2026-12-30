#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequencePlayback.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

namespace sw
{
    namespace
    {
        struct SequencePlaybackInternal
        {
            /** @brief 항목 @p item 의 구간 처리기에 넘길 문맥을 채웁니다(구간 갱신 · 정리가 함께 쓴다). */
            static SequenceSpanHandler::Context makeSpanContext( const SequencePlayback::Context& context, const SequenceTrackItem& item, GameObject* pTarget, SequenceSpanState& state, int32 frame )
            {
                SequenceSpanHandler::Context spanContext( context._framesPerSecond, context._playRate );
                spanContext._pManager = context._pManager;
                spanContext._pAsset   = &context._asset;
                spanContext._pItem    = &item;
                spanContext._pTarget  = pTarget;
                spanContext._pState   = &state;
                spanContext._frame    = frame;
                return spanContext;
            }

            /** @brief 구간 동안 대상의 활성 상태를 정하는 종류인지 반환합니다. 표에 없는 종류는 아무것도 하지 않습니다. */
            static bool affectsTarget( const SequenceTrackItem& item )
            {
                const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
                return pInfo != nullptr && pInfo->_bDrivesTarget;
            }

            /** @brief 시작 프레임을 지날 때 알리는 종류인지 반환합니다. */
            static bool shouldFireOnCross( const SequenceTrackItem& item )
            {
                const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
                return pInfo != nullptr && pInfo->_bFiresOnCross;
            }

            /** @brief 그 바인딩을 덮는 활성 클립이 하나라도 있으면 true 입니다. */
            static bool isTargetCovered( const vector<const SequenceTrackItem*>& listActive, uint32 bindingID )
            {
                for ( const SequenceTrackItem* pActive : listActive )
                {
                    const bool bActiveDrivesTarget = pActive != nullptr && affectsTarget( *pActive ) && pActive->_binding == bindingID;
                    if ( bActiveDrivesTarget )
                        return true;
                }
                return false;
            }

            /** @brief 구간 @p segment 에서 문턱을 넘은 이벤트를 @p outListCrossedEvent 에 덧붙입니다(비우지 않는다). */
            static void appendCrossedEvents( const SequenceAsset& asset, const SequencePlaybackSegment& segment, vector<const SequenceTrackItem*>& outListCrossedEvent )
            {
                for ( const SequenceTrackItem& item : asset._listItem )
                {
                    if ( shouldFireOnCross( item ) == false || segment.hasCrossed( item._start ) == false )
                        continue;
                    outListCrossedEvent.push_back( &item );
                    SW_LOG_INFO_ID( "SequenceTimeline.SequenceEvent", "Sequence event %# on binding %#%#", item._name.c_str(), item._binding, segment.isForward() ? "" : " (backwards)" );
                }
            }

            /** @brief 프로퍼티 트랙 대상의 덮어쓰기를 지웁니다(`AnimatedValue::_bUnset`). */
            static void clearProperty( GameObject* pTarget, const SequenceKeyTrack& track )
            {
                Component*    pComponent{ nullptr };
                string_view   path;
                AnimatedValue value{};
                if ( SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) == false )
                    return;
                value._bUnset = true;
                (void)pComponent->writeAnimatedValue( path, value );
            }
        };
    } // namespace

    SequenceSpanState::SequenceSpanState( uint32 itemIndex )
        : _clip{}
        , _animatorOverride{}
        , _overrideID{ 0 }
        , _playingID{ 0 }
        , _subtitleLineID{ 0 }
        , _itemIndex{ itemIndex }
        , _bInside{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SequenceSpanHandler::Context::Context( float32 framesPerSecond, float32 playRate )
        : _framesPerSecond{ framesPerSecond }
        , _playRate{ playRate }
    {
        SW_ASSERT( framesPerSecond > 0.0f && playRate != 0.0f );
    }

    SequencePlayback::RestoreEntry::RestoreEntry()
        : _arrValue{}
        , _sourceIndex{ 0 }
        , _bFromTrack{ SW_FALSE }
        , _bActive{ SW_FALSE }
        , _bUnset{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SequencePlayback::SequencePlayback()
        : _listSpawned{}
        , _listSpan{}
        , _listRestore{}
        , _cameraCut{}
        , _bRestoreCaptured{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void SequencePlayback::captureRestore( const Context& context )
    {
        _listRestore.clear();
        _bRestoreCaptured               = SW_TRUE;
        const SequenceAsset&      asset = context._asset;
        const SequenceBindingView view  = makeBindingView( context );
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem& item = asset._listItem[itemIndex];
            if ( SequencePlaybackInternal::affectsTarget( item ) == false )
                continue;
            const GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, item._binding );
            if ( pTarget == nullptr )
                continue;
            RestoreEntry entry;
            entry._sourceIndex = itemIndex;
            entry._bActive     = pTarget->isActiveSelf() ? SW_TRUE : SW_FALSE;
            _listRestore.push_back( entry );
        }
        for ( uint32 trackIndex = 0; trackIndex < static_cast<uint32>( asset._listTrack.size() ); ++trackIndex )
        {
            const SequenceKeyTrack& track = asset._listTrack[trackIndex];
            RestoreEntry            entry;
            entry._sourceIndex    = trackIndex;
            entry._bFromTrack     = SW_TRUE;
            GameObject*   pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, track._binding );
            Component*    pComponent{ nullptr };
            string_view   path;
            AnimatedValue value{};
            if ( track._type == SequenceTrackType::Property && SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) )
                entry._bUnset = value._bUnset ? SW_TRUE : SW_FALSE;
            if ( SequenceTimelineUtil::readTrackValues( pTarget, track, entry._arrValue, kSequenceMaxChannelCount ) )
                _listRestore.push_back( entry );
        }
    }

    void SequencePlayback::discardRestore()
    {
        _listRestore.clear();
        _bRestoreCaptured = SW_FALSE;
    }

    SequencePlayback::AppliedItems SequencePlayback::apply( const Context& context, const SequencePlaybackStep& step, const Component* pSpawner )
    {
        AppliedItems applied;
        applyFrame( context, step._frame );
        for ( uint32 segmentIndex = 0; segmentIndex < step._segmentCount; ++segmentIndex )
        {
            SequencePlaybackInternal::appendCrossedEvents( context._asset, step._arrSegment[segmentIndex], applied._listCrossedEvent );
        }
        if ( pSpawner != nullptr )
            applySpawns( context, step._frame, *pSpawner );
        applySpans( context, step._frame, applied._listEnteredSpan );
        return applied;
    }

    void SequencePlayback::release( const Context& context )
    {
        releaseSpans( context );
        // 되돌림이 스폰 바인딩을 다시 풀지 않도록 스폰을 먼저 지운다.
        if ( context._pManager != nullptr )
        {
            for ( const SequenceSpawnedObject& spawned : _listSpawned )
            {
                context._pManager->destroyGameObject( spawned._object );
            }
        }
        _listSpawned.clear();
        // 카메라 컷은 컷 구간이 끝나야 해제되므로, 구간 안에서 끝나면 여기서 해제한다(게임 카메라가 원래 규칙으로 돌아간다).
        _cameraCut.reset();
        if ( _bRestoreCaptured == SW_TRUE )
            applyRestore( context );
        discardRestore();
    }

    bool SequencePlayback::isHolding() const
    {
        const bool bHoldsItems = _listSpawned.empty() == false || _listSpan.empty() == false;
        return bHoldsItems || _cameraCut.isActive() || _bRestoreCaptured == SW_TRUE;
    }

    SequenceBindingView SequencePlayback::makeBindingView( const Context& context ) const
    {
        SequenceBindingView view;
        view._pAsset       = &context._asset;
        view._pListSlot    = &context._listSlot;
        view._pListSpawned = &_listSpawned;
        return view;
    }

    void SequencePlayback::serializeState( StateIO& io, SequencePlayer& inoutPlayer )
    {
        uint8 bRestoreCaptured = _bRestoreCaptured;
        io.flag( bRestoreCaptured );
        vector<RestoreEntry>  listRead;
        vector<RestoreEntry>& listRestore = io.isReading() ? listRead : _listRestore;
        io.list( listRestore, []( StateIO& entryIO, RestoreEntry& entry )
        {
            for ( float64& value : entry._arrValue )
            {
                entryIO.value( value );
            }
            entryIO.value( entry._sourceIndex );
            entry._bFromTrack = entryIO.bitFlag( entry._bFromTrack );
            entry._bActive    = entryIO.bitFlag( entry._bActive );
            entry._bUnset     = entryIO.bitFlag( entry._bUnset );
        } );
        io.value( inoutPlayer );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _listRestore      = std::move( listRead );
        _bRestoreCaptured = bRestoreCaptured;
    }

    void SequencePlayback::applyFrame( const Context& context, int32 frame )
    {
        if ( context._pManager == nullptr )
            return;

        const SequenceAsset&             asset = context._asset;
        const SequenceBindingView        view  = makeBindingView( context );
        vector<const SequenceTrackItem*> listActive;
        asset.collectActiveItems( frame, listActive );

        // 대상마다 원하는 상태는 하나다. 그 대상을 덮는 활성 클립이 있으면 켜짐이다. 바뀔 때만 설정한다(클립마다 끄고 켜면
        // 클립이 둘인 대상이 매 프레임 꺼졌다 켜져 렌더 집합이 두 번 흔들린다).
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            if ( SequencePlaybackInternal::affectsTarget( item ) == false )
                continue;
            GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, item._binding );
            if ( pTarget == nullptr )
                continue;
            const bool bCovered = SequencePlaybackInternal::isTargetCovered( listActive, item._binding );
            if ( pTarget->isActiveSelf() != bCovered )
                pTarget->setActive( bCovered );
        }

        if ( asset.hasCameraCut() )
        {
            // 덮는 컷 가운데 가장 늦게 시작한 것의 카메라를 게임 카메라로 고른다. 덮는 컷이 없으면 자리만 쥔다.
            const SequenceTrackItem* pCut       = asset.findCameraCut( frame );
            GameObject*              pCutTarget = pCut != nullptr ? SequenceTimelineUtil::findTarget( context._pManager, view, pCut->_binding ) : nullptr;
            CameraComponent*         pCamera    = pCutTarget != nullptr ? pCutTarget->getComponent<CameraComponent>() : nullptr;
            context._pManager->getCameraRegistry().setCutCamera( _cameraCut, pCamera );
        }

        const float32 keyFrame = static_cast<float32>( frame );
        for ( const SequenceKeyTrack& track : asset._listTrack )
        {
            GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, track._binding );
            if ( pTarget == nullptr )
                continue;
            const SequenceAsset::TrackTypeInfo* const pInfo = SequenceAsset::findTrackTypeInfo( track._type );
            if ( pInfo != nullptr )
                pInfo->_pHandler->_pApply( pTarget, track, keyFrame );
        }
    }

    void SequencePlayback::applySpawns( const Context& context, int32 frame, const Component& spawner )
    {
        GameObjectManager* const pManager = context._pManager;
        if ( pManager == nullptr )
            return;
        const SequenceAsset& asset = context._asset;
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem&    item  = asset._listItem[itemIndex];
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo == nullptr || pInfo->_bSpawns == false )
                continue;
            const int32 windowStart = item._start - asset.getPrerollFrames( item );
            const bool  bInWindow   = windowStart <= frame && frame <= item._end;
            const bool  bShown      = item.containsFrame( frame );

            const size_t spawnedIndex = VectorUtil::findIndexBy<&SequenceSpawnedObject::_itemIndex>( _listSpawned, itemIndex ).value_or( _listSpawned.size() );
            const bool   bSpawned     = spawnedIndex < _listSpawned.size();

            if ( bInWindow == false )
            {
                if ( bSpawned )
                {
                    pManager->destroyGameObject( _listSpawned[spawnedIndex]._object );
                    VectorUtil::removeAt( _listSpawned, spawnedIndex );
                }
                continue;
            }

            if ( bSpawned == false )
            {
                // 스폰한 오브젝트의 이름은 바인딩 이름이다(읽기가 스폰 항목의 바인딩이 있음을 봤다).
                const SequenceBinding* pBinding = asset.findBinding( item._binding );
                const utf8*            pName    = pBinding != nullptr ? pBinding->_name.c_str() : item._name.c_str();
                GameObject*            pObject  = spawner.spawnChild( item._spawnPrefab, SpawnedChildKey::make( 0, itemIndex ), pName );
                SequenceSpawnedObject  spawned;
                spawned._itemIndex = itemIndex;
                if ( pObject == nullptr )
                {
                    SW_LOG_ERROR_ID( "SequenceTimeline.SequenceSpawnCouldNot", "Sequence spawn '%#' could not spawn prefab '%#' - the item spawns nothing until its span is left", item._name, item._spawnPrefab );
                    _listSpawned.push_back( spawned ); // 실패도 기억해 구간이 끝날 때까지 다시 시도하지 않는다
                    continue;
                }
                spawned._object = pObject->getHandle();
                _listSpawned.push_back( spawned );
                // 프리팹 상태는 틱 뒤에 채워지고 루트가 켜진 채 오므로, 프리롤 동안이면 그 뒤에 끈다(구조 변경 큐는 먼저 넣은 순서대로 돈다).
                if ( bShown == false )
                {
                    const GameObjectHandle handle = spawned._object;
                    pManager->executeOrDeferPostTick( [pManager, handle]
                    {
                        GameObject* pSpawnedObject = pManager->resolveGameObject( handle );
                        if ( pSpawnedObject != nullptr )
                            pSpawnedObject->setActive( false );
                    } );
                }
                continue;
            }

            GameObject* pObject = pManager->resolveGameObject( _listSpawned[spawnedIndex]._object );
            if ( pObject != nullptr && pObject->isActiveSelf() != bShown )
                pObject->setActive( bShown );
        }
    }

    void SequencePlayback::applySpans( const Context& context, int32 frame, vector<const SequenceTrackItem*>& outListEntered )
    {
        const SequenceAsset&      asset = context._asset;
        const SequenceBindingView view  = makeBindingView( context );
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem&    item  = asset._listItem[itemIndex];
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo == nullptr || pInfo->_pSpanHandler == nullptr )
                continue;
            const SequenceSpanHandler& handler = *pInfo->_pSpanHandler;
            SequenceSpanState*         pState  = VectorUtil::findBy<&SequenceSpanState::_itemIndex>( _listSpan, itemIndex );
            const bool                 bInside = item.containsFrame( frame );
            const bool                 bWas    = pState != nullptr && pState->_bInside == SW_TRUE;
            if ( bInside == false && bWas == false )
                continue;
            GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, item._binding );
            // 대상이 필요한 항목인데 묶이지 않았으면 들어가지 않는다(재생은 시작 때 누락을 오류로 멈춘다).
            const bool bEntering      = bInside && bWas == false;
            const bool bTargetMissing = item._binding != kSequenceNoBinding && pTarget == nullptr;
            if ( bEntering && bTargetMissing )
                continue;
            if ( pState == nullptr )
            {
                _listSpan.emplace_back( itemIndex );
                pState = &_listSpan.back();
            }
            const SequenceSpanHandler::Context spanContext = SequencePlaybackInternal::makeSpanContext( context, item, pTarget, *pState, frame );
            if ( bEntering )
            {
                pState->_bInside = SW_TRUE;
                if ( handler._pEnter != nullptr )
                    handler._pEnter( spanContext );
                outListEntered.push_back( &item );
            }
            if ( bInside && handler._pUpdate != nullptr )
                handler._pUpdate( spanContext );
            if ( bInside == false )
            {
                if ( handler._pExit != nullptr )
                    handler._pExit( spanContext );
                pState->_bInside = SW_FALSE;
            }
        }
    }

    void SequencePlayback::releaseSpans( const Context& context )
    {
        const SequenceAsset&      asset = context._asset;
        const SequenceBindingView view  = makeBindingView( context );
        for ( SequenceSpanState& state : _listSpan )
        {
            const bool bLive = state._bInside == SW_TRUE && state._itemIndex < asset._listItem.size();
            if ( bLive == false )
                continue;
            const SequenceTrackItem&    item      = asset._listItem[state._itemIndex];
            const SequenceItemTypeInfo* pInfo     = SequenceAsset::findItemTypeInfo( item._type );
            const bool                  bHasLeave = pInfo != nullptr && pInfo->_pSpanHandler != nullptr && pInfo->_pSpanHandler->_pExit != nullptr;
            if ( bHasLeave == false )
                continue;
            GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, item._binding );
            pInfo->_pSpanHandler->_pExit( SequencePlaybackInternal::makeSpanContext( context, item, pTarget, state, item._end + 1 ) );
        }
        _listSpan.clear();
    }

    void SequencePlayback::applyRestore( const Context& context ) const
    {
        const SequenceAsset&      asset = context._asset;
        const SequenceBindingView view  = makeBindingView( context );
        // 거꾸로 돈다 — 같은 대상을 두 트랙이 몰았으면 먼저 기억한 값(재생 전의 값)이 마지막에 남는다.
        for ( auto it = _listRestore.rbegin(); it != _listRestore.rend(); ++it )
        {
            const RestoreEntry& entry = *it;
            if ( entry._bFromTrack == SW_TRUE )
            {
                if ( entry._sourceIndex >= asset._listTrack.size() )
                    continue;
                const SequenceKeyTrack&                   track   = asset._listTrack[entry._sourceIndex];
                GameObject*                               pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, track._binding );
                const SequenceAsset::TrackTypeInfo* const pInfo   = SequenceAsset::findTrackTypeInfo( track._type );
                if ( pTarget == nullptr || pInfo == nullptr )
                    continue;
                if ( entry._bUnset == SW_TRUE )
                    SequencePlaybackInternal::clearProperty( pTarget, track ); // 재생 전에 덮어쓰지 않던 값은 덮어쓰기를 지운다
                else
                    pInfo->_pHandler->_pWrite( pTarget, track, entry._arrValue );
                continue;
            }
            if ( entry._sourceIndex >= asset._listItem.size() )
                continue;
            GameObject* pTarget = SequenceTimelineUtil::findTarget( context._pManager, view, asset._listItem[entry._sourceIndex]._binding );
            const bool  bActive = entry._bActive == SW_TRUE;
            if ( pTarget != nullptr && pTarget->isActiveSelf() != bActive )
                pTarget->setActive( bActive );
        }
    }
} // namespace sw
