#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

namespace sw
{
    namespace
    {
        struct SequenceTimelineUtilInternal
        {
            /** @brief 항목 @p item 의 구간 처리기에 넘길 문맥을 채웁니다(구간 갱신 · 정리가 함께 쓴다). */
            static SequenceSpanHandler::Context makeSpanContext( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceTrackItem& item, GameObject* pTarget,
                                                                 SequenceSpanState& state, float32 framesPerSecond, float32 playRate, int32 frame )
            {
                SequenceSpanHandler::Context context( framesPerSecond, playRate );
                context._pManager = pManager;
                context._pAsset   = &asset;
                context._pItem    = &item;
                context._pTarget  = pTarget;
                context._pState   = &state;
                context._frame    = frame;
                return context;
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

            /** @brief 축 하나(0 은 x, 1 은 y, 2 는 z)입니다. */
            static float32& getAxisOf( float3& value, uint32 axis )
            {
                if ( axis == 0 )
                    return value._x;
                if ( axis == 1 )
                    return value._y;
                return value._z;
            }

            /** @brief 트랜스폼 트랙의 아홉 채널을 대상 SceneComponent 에 씁니다. 키가 없는 채널은 지금 값을 둔다. */
            static void applyTransformTrack( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame )
            {
                SceneComponent* pScene = pTarget->getPrimarySceneComponent();
                if ( pScene == nullptr || track._listChannel.size() < kSequenceTransformChannelCount )
                    return;
                float3 arrValue[3] = { pScene->getZeroOriginPosition(), pScene->getLocalRotation(), pScene->getLocalScale() };
                bool   arrKeyed[3] = { false, false, false };
                for ( uint32 channelIndex = 0; channelIndex < kSequenceTransformChannelCount; ++channelIndex )
                {
                    // 키가 없는 채널은 지금 값을 둔다.
                    const optional<float32> value = track._listChannel[channelIndex].evaluate( frame );
                    if ( value.has_value() == false )
                        continue;
                    const uint32 groupIndex                             = channelIndex / 3;
                    getAxisOf( arrValue[groupIndex], channelIndex % 3 ) = *value;
                    arrKeyed[groupIndex]                                = true;
                }
                // 키가 있는 그룹만 쓴다. 키 없는 회전과 크기까지 쓰면 트랜스폼이 프레임마다 더티가 된다.
                if ( arrKeyed[0] )
                    pScene->setZeroOriginPosition( arrValue[0] ); // 키는 원점 0 기준이다 — 월드 원점을 옮겨도 루트가 제자리다
                if ( arrKeyed[1] )
                    pScene->setLocalRotation( arrValue[1] );
                if ( arrKeyed[2] )
                    pScene->setLocalScale( arrValue[2] );
            }

            /** @brief 그 프레임의 채널 값입니다. 섞지 않는 값(bool · 열거)은 지난 마지막 키의 값을 쓴다(첫 키 앞은 첫 키). */
            static optional<float32> evaluateChannel( const FloatCurve& channel, float32 frame, bool bStep )
            {
                if ( bStep == false || channel._listKey.empty() )
                    return channel.evaluate( frame );
                float32 value = channel._listKey.front()._value;
                for ( const FloatCurveKey& key : channel._listKey )
                {
                    if ( key._time > frame + kSequenceKeyFrameTolerance )
                        break;
                    value = key._value;
                }
                return value;
            }

            /** @brief 프로퍼티 트랙의 채널들을 대상 값의 성분에 씁니다. 키가 없는 채널은 지금 값을 둔다. */
            static void applyPropertyTrack( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame )
            {
                Component*    pComponent{ nullptr };
                string_view   path;
                AnimatedValue value{};
                if ( SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) == false )
                    return;
                const uint32 count = MathUtil::min( value._channelCount, static_cast<uint32>( track._listChannel.size() ) );
                bool         bKeyed{ false };
                for ( uint32 channelIndex = 0; channelIndex < count; ++channelIndex )
                {
                    const optional<float32> keyed = evaluateChannel( track._listChannel[channelIndex], frame, value._bStep );
                    if ( keyed.has_value() == false )
                        continue;
                    value._arrChannel[channelIndex] = static_cast<float64>( *keyed );
                    bKeyed                          = true;
                }
                if ( bKeyed == false )
                    return;
                value._bUnset = false;
                (void)pComponent->writeAnimatedValue( path, value );
            }

            /** @brief 리그 슬롯 트랙의 가중치를 대상의 `PoseModifierComponent` 에 씁니다. 키나 슬롯 이름이 없으면 건드리지 않습니다. */
            static void applyRigSlotTrack( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame )
            {
                const bool bNoRigKeys = track._propertyPath.empty() || track._listChannel.empty() || track._listChannel[0]._listKey.empty();
                if ( bNoRigKeys )
                    return;
                PoseModifierComponent* pModifier = pTarget->getComponent<PoseModifierComponent>();
                if ( pModifier == nullptr )
                    return;
                pModifier->setSlotWeight( hashed_string( track._propertyPath.c_str() ), SequenceTimelineUtilInternal::sampleRigSlotWeight( track, frame ) );
            }

            /** @brief 렌즈 값(화각 · 초점 · 조리개 · 시프트 x · y)을 카메라에 씁니다. @p pArrKeyed 가 거짓인 채널은 지금 값을 둔다(nullptr 이면 모두 쓴다). */
            static bool isChannelKeyed( const bool* pArrKeyed, uint32 channelIndex )
            {
                return pArrKeyed == nullptr || pArrKeyed[channelIndex];
            }

            static void writeLens( CameraComponent& camera, const float64* pArrValue, const bool* pArrKeyed )
            {
                if ( isChannelKeyed( pArrKeyed, kSequenceLensFieldOfView ) )
                    camera.setFieldOfViewY( static_cast<float32>( pArrValue[kSequenceLensFieldOfView] ) ); // 범위 밖이면 카메라가 거절한다(파일 검사가 키를 먼저 본다)
                DepthOfFieldSettings lens = camera.getDepthOfField();
                if ( isChannelKeyed( pArrKeyed, kSequenceLensFocusDistance ) )
                    lens._focusDistance = MathUtil::max( static_cast<float32>( pArrValue[kSequenceLensFocusDistance] ), 0.0f );
                if ( isChannelKeyed( pArrKeyed, kSequenceLensAperture ) )
                    lens._aperture = MathUtil::max( static_cast<float32>( pArrValue[kSequenceLensAperture] ), 0.0f );
                if ( isChannelKeyed( pArrKeyed, kSequenceLensFocusDistance ) || isChannelKeyed( pArrKeyed, kSequenceLensAperture ) )
                    camera.setDepthOfField( lens );
                float2 shift = camera.getLensShift();
                if ( isChannelKeyed( pArrKeyed, kSequenceLensShiftX ) )
                    shift._x = static_cast<float32>( pArrValue[kSequenceLensShiftX] );
                if ( isChannelKeyed( pArrKeyed, kSequenceLensShiftY ) )
                    shift._y = static_cast<float32>( pArrValue[kSequenceLensShiftY] );
                if ( isChannelKeyed( pArrKeyed, kSequenceLensShiftX ) || isChannelKeyed( pArrKeyed, kSequenceLensShiftY ) )
                    camera.setLensShift( shift );
            }

            /** @brief 렌즈 트랙의 키가 있는 채널만 대상 카메라에 씁니다(언리얼 CineCamera 키와 같다 — 키 없는 채널은 카메라 값 그대로). */
            static void applyLensTrack( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame )
            {
                CameraComponent* pCamera = pTarget->getComponent<CameraComponent>();
                if ( pCamera == nullptr || track._listChannel.size() < kSequenceLensChannelCount )
                    return;
                float64 arrValue[kSequenceLensChannelCount]{};
                bool    arrKeyed[kSequenceLensChannelCount]{};
                bool    bAnyKey = false;
                for ( uint32 channelIndex = 0; channelIndex < kSequenceLensChannelCount; ++channelIndex )
                {
                    const optional<float32> value = track._listChannel[channelIndex].evaluate( frame );
                    arrKeyed[channelIndex]        = value.has_value();
                    arrValue[channelIndex]        = static_cast<float64>( value.value_or( 0.0f ) );
                    bAnyKey                       = bAnyKey || value.has_value();
                }
                if ( bAnyKey )
                    writeLens( *pCamera, arrValue, arrKeyed );
            }

            /** @brief 채널 셋(x · y · z)을 벡터로 읽습니다. */
            static float3 toFloat3( const float64* pValues )
            {
                return float3{ static_cast<float32>( pValues[0] ), static_cast<float32>( pValues[1] ), static_cast<float32>( pValues[2] ) };
            }

            /** @brief 트랜스폼 트랙 대상의 지금 값(로컬 이동 · 회전 · 크기)을 아홉 채널로 읽습니다. */
            static bool readTransformTrack( GameObject* pTarget, const SequenceKeyTrack&, float64* pOutValues )
            {
                const SceneComponent* pScene = pTarget->getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return false;
                const float3 arrValue[3] = { pScene->getZeroOriginPosition(), pScene->getLocalRotation(), pScene->getLocalScale() };
                for ( uint32 groupIndex = 0; groupIndex < 3; ++groupIndex )
                {
                    pOutValues[groupIndex * 3 + 0] = arrValue[groupIndex]._x;
                    pOutValues[groupIndex * 3 + 1] = arrValue[groupIndex]._y;
                    pOutValues[groupIndex * 3 + 2] = arrValue[groupIndex]._z;
                }
                return true;
            }

            static void writeTransformTrack( GameObject* pTarget, const SequenceKeyTrack&, const float64* pValues )
            {
                SceneComponent* pScene = pTarget->getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                pScene->setZeroOriginPosition( toFloat3( pValues ) );
                pScene->setLocalRotation( toFloat3( pValues + 3 ) );
                pScene->setLocalScale( toFloat3( pValues + 6 ) );
            }

            /** @brief 프로퍼티 트랙 대상의 지금 값을 채널 수만큼 읽습니다(값보다 채널이 많으면 남는 채널은 0). */
            static bool readPropertyTrack( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutValues )
            {
                Component*    pComponent{ nullptr };
                string_view   path;
                AnimatedValue value{};
                if ( SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) == false )
                    return false;
                for ( size_t channelIndex = 0; channelIndex < track._listChannel.size(); ++channelIndex )
                {
                    pOutValues[channelIndex] = channelIndex < value._channelCount ? value._arrChannel[channelIndex] : 0.0;
                }
                return true;
            }

            static void writePropertyTrack( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pValues )
            {
                Component*    pComponent{ nullptr };
                string_view   path;
                AnimatedValue value{};
                if ( SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) == false )
                    return;
                value._channelCount = MathUtil::min( value._channelCount, static_cast<uint32>( track._listChannel.size() ) );
                for ( uint32 channelIndex = 0; channelIndex < value._channelCount; ++channelIndex )
                {
                    value._arrChannel[channelIndex] = pValues[channelIndex];
                }
                value._bUnset = false;
                (void)pComponent->writeAnimatedValue( path, value );
            }

            /** @brief 리그 슬롯 트랙 대상의 지금 가중치를 읽습니다. */
            static bool readRigSlotTrack( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutValues )
            {
                const PoseModifierComponent* pModifier = pTarget->getComponent<PoseModifierComponent>();
                if ( pModifier == nullptr )
                    return false;
                pOutValues[0] = pModifier->getSlotWeight( hashed_string( track._propertyPath.c_str() ) );
                return true;
            }

            static void writeRigSlotTrack( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pValues )
            {
                PoseModifierComponent* pModifier = pTarget->getComponent<PoseModifierComponent>();
                if ( pModifier != nullptr )
                    pModifier->setSlotWeight( hashed_string( track._propertyPath.c_str() ), static_cast<float32>( pValues[0] ) );
            }

            /** @brief 렌즈 트랙 대상 카메라의 지금 값(화각 · 초점 · 조리개 · 시프트)을 읽습니다. */
            static bool readLensTrack( GameObject* pTarget, const SequenceKeyTrack&, float64* pOutValues )
            {
                const CameraComponent* pCamera = pTarget->getComponent<CameraComponent>();
                if ( pCamera == nullptr )
                    return false;
                pOutValues[kSequenceLensFieldOfView]   = pCamera->getFieldOfViewY();
                pOutValues[kSequenceLensFocusDistance] = pCamera->getDepthOfField()._focusDistance;
                pOutValues[kSequenceLensAperture]      = pCamera->getDepthOfField()._aperture;
                pOutValues[kSequenceLensShiftX]        = pCamera->getLensShift()._x;
                pOutValues[kSequenceLensShiftY]        = pCamera->getLensShift()._y;
                return true;
            }

            static void writeLensTrack( GameObject* pTarget, const SequenceKeyTrack&, const float64* pValues )
            {
                CameraComponent* pCamera = pTarget->getComponent<CameraComponent>();
                if ( pCamera != nullptr )
                    writeLens( *pCamera, pValues, nullptr );
            }

            /** @brief 그 프레임을 덮는 카메라 컷 가운데 가장 늦게 시작한 것(`SequenceAsset::findCameraCut`)의 카메라를 게임 카메라로 고릅니다. 덮는 컷이 없으면 자리만 쥡니다. */
            static void applyCameraCut( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, Subscription& inoutCameraCut )
            {
                const SequenceTrackItem* pCut    = asset.findCameraCut( frame );
                GameObject*              pTarget = pCut != nullptr ? SequenceTimelineUtil::findTarget( pManager, bindings, pCut->_binding ) : nullptr;
                CameraComponent*         pCamera = pTarget != nullptr ? pTarget->getComponent<CameraComponent>() : nullptr;
                pManager->getCameraRegistry().setCutCamera( inoutCameraCut, pCamera );
            }

            /** @brief 항목 @p itemIndex 의 구간 상태입니다. 없으면 nullptr 입니다. */
            static SequenceSpanState* findSpan( vector<SequenceSpanState>& listSpan, uint32 itemIndex )
            {
                return VectorUtil::findBy<&SequenceSpanState::_itemIndex>( listSpan, itemIndex );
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

            /** @brief `readTrackValues` 가 읽은 값을 대상에 그대로 씁니다(되돌리기). 채널 수는 트랙 종류입니다. 대상 · 컴포넌트가 없으면 아무것도 하지 않습니다. */
            static void writeTrackValues( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pArrValue )
            {
                if ( pTarget == nullptr || pArrValue == nullptr )
                    return;
                const SequenceAsset::TrackTypeInfo* const pInfo = SequenceAsset::findTrackTypeInfo( track._type );
                if ( pInfo != nullptr )
                    pInfo->_pHandler->_pWrite( pTarget, track, pArrValue );
            }

            /**
             * @brief 리그 슬롯 트랙의 @p frame 가중치입니다(0..1 로 자른다). 키가 없으면 1(슬롯을 정하지 않은 것과 같다)입니다.
             * @details 언리얼 Control Rig 트랙의 가중치 커브, 유니티 Animation Rigging 의 Rig Weight 키에 해당한다.
             */
            static float32 sampleRigSlotWeight( const SequenceKeyTrack& track, float32 frame )
            {
                // 무게 트랙에 키가 없으면 슬롯을 다 건다(1) — 무게 트랙의 계약이다.
                const optional<float32> weight = track.evaluateChannel( 0, frame );
                return weight.has_value() ? MathUtil::saturate( *weight ) : 1.0f;
            }
        };
    } // namespace

    const SequenceTrackHandler kSequenceTransformTrackHandler{ &SequenceTimelineUtilInternal::applyTransformTrack, &SequenceTimelineUtilInternal::readTransformTrack,
                                                               &SequenceTimelineUtilInternal::writeTransformTrack };
    const SequenceTrackHandler kSequencePropertyTrackHandler{ &SequenceTimelineUtilInternal::applyPropertyTrack, &SequenceTimelineUtilInternal::readPropertyTrack,
                                                              &SequenceTimelineUtilInternal::writePropertyTrack };
    const SequenceTrackHandler kSequenceRigSlotTrackHandler{ &SequenceTimelineUtilInternal::applyRigSlotTrack, &SequenceTimelineUtilInternal::readRigSlotTrack,
                                                             &SequenceTimelineUtilInternal::writeRigSlotTrack };
    const SequenceTrackHandler kSequenceLensTrackHandler{ &SequenceTimelineUtilInternal::applyLensTrack, &SequenceTimelineUtilInternal::readLensTrack, &SequenceTimelineUtilInternal::writeLensTrack };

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

    SequenceRestoreEntry::SequenceRestoreEntry()
        : _arrValue{}
        , _sourceIndex{ 0 }
        , _bFromTrack{ SW_FALSE }
        , _bActive{ SW_FALSE }
        , _bUnset{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SequenceSpanHandler::Context::Context( float32 framesPerSecond, float32 playRate )
        : _framesPerSecond{ framesPerSecond }
        , _playRate{ playRate }
    {
        SW_ASSERT( framesPerSecond > 0.0f && playRate != 0.0f );
    }

    SequencePlaybackState::SequencePlaybackState()
        : _listSpawned{}
        , _listSpan{}
        , _listRestore{}
        , _cameraCut{}
        , _bRestoreCaptured{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    GameObjectHandle SequenceBindingView::findHandle( uint32 bindingID ) const
    {
        if ( bindingID == kSequenceNoBinding )
            return GameObjectHandle{};
        // 스폰 바인딩은 시퀀스가 채운다 — 씬의 칸을 보지 않는다(스폰 전이면 아직 없다).
        if ( _pAsset != nullptr && _pListSpawned != nullptr )
        {
            const SequenceSpawnedObject* pSpawned = VectorUtil::findIf( *_pListSpawned, [this, bindingID]( const SequenceSpawnedObject& spawned )
            {
                return spawned._itemIndex < _pAsset->_listItem.size() && _pAsset->_listItem[spawned._itemIndex]._binding == bindingID;
            } );
            if ( pSpawned != nullptr )
                return pSpawned->_object;
            if ( _pAsset->findSpawnItem( bindingID ) != nullptr )
                return GameObjectHandle{};
        }
        if ( _pListSlot == nullptr )
            return GameObjectHandle{};
        const SequenceBindingSlot* pSlot = VectorUtil::findBy<&SequenceBindingSlot::_binding>( *_pListSlot, bindingID );
        return pSlot != nullptr ? pSlot->_object : GameObjectHandle{};
    }

    void SequenceBindingView::collectHandles( unordered_map<uint32, GameObjectHandle>& outMapHandle ) const
    {
        outMapHandle.clear();
        // `emplace` 는 먼저 넣은 것을 지킨다 — 차례가 `findHandle` 의 우선순위다(스폰한 오브젝트 → 아직 없는 스폰 바인딩 → 표의 칸).
        if ( _pAsset != nullptr && _pListSpawned != nullptr )
        {
            for ( const SequenceSpawnedObject& spawned : *_pListSpawned )
            {
                if ( spawned._itemIndex < _pAsset->_listItem.size() )
                    outMapHandle.emplace( _pAsset->_listItem[spawned._itemIndex]._binding, spawned._object );
            }
            for ( const SequenceTrackItem& item : _pAsset->_listItem )
            {
                const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
                if ( pInfo != nullptr && pInfo->_bSpawns )
                    outMapHandle.emplace( item._binding, GameObjectHandle{} );
            }
        }
        if ( _pListSlot != nullptr )
        {
            for ( const SequenceBindingSlot& slot : *_pListSlot )
            {
                outMapHandle.emplace( slot._binding, slot._object );
            }
        }
        outMapHandle.erase( kSequenceNoBinding );
    }

    void SequenceTimelineUtil::applySpawns( GameObjectManager* pManager, const SequenceAsset& asset, int32 frame, const Component& spawner, vector<SequenceSpawnedObject>& inoutListSpawned )
    {
        if ( pManager == nullptr )
            return;
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem&    item  = asset._listItem[itemIndex];
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo == nullptr || pInfo->_bSpawns == false )
                continue;
            const int32 windowStart = item._start - asset.getPrerollFrames( item );
            const bool  bInWindow   = windowStart <= frame && frame <= item._end;
            const bool  bShown      = item.containsFrame( frame );

            const size_t spawnedIndex = VectorUtil::findIndexBy<&SequenceSpawnedObject::_itemIndex>( inoutListSpawned, itemIndex ).value_or( inoutListSpawned.size() );
            const bool   bSpawned     = spawnedIndex < inoutListSpawned.size();

            if ( bInWindow == false )
            {
                if ( bSpawned )
                {
                    pManager->destroyGameObject( inoutListSpawned[spawnedIndex]._object );
                    VectorUtil::removeAt( inoutListSpawned, static_cast<size_t>( spawnedIndex ) );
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
                    inoutListSpawned.push_back( spawned ); // 실패도 기억해 구간이 끝날 때까지 다시 시도하지 않는다
                    continue;
                }
                spawned._object = pObject->getHandle();
                inoutListSpawned.push_back( spawned );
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

            GameObject* pObject = pManager->resolveGameObject( inoutListSpawned[spawnedIndex]._object );
            if ( pObject != nullptr && pObject->isActiveSelf() != bShown )
                pObject->setActive( bShown );
        }
    }

    void SequenceTimelineUtil::releaseSpawns( GameObjectManager* pManager, vector<SequenceSpawnedObject>& inoutListSpawned )
    {
        if ( pManager != nullptr )
        {
            for ( const SequenceSpawnedObject& spawned : inoutListSpawned )
            {
                pManager->destroyGameObject( spawned._object );
            }
        }
        inoutListSpawned.clear();
    }

    void SequenceTimelineUtil::applyFrame( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, Subscription& inoutCameraCut )
    {
        if ( pManager == nullptr )
            return;

        vector<const SequenceTrackItem*> listActive;
        asset.collectActiveItems( frame, listActive );

        // 대상마다 원하는 상태는 하나다. 그 대상을 덮는 활성 클립이 있으면 켜짐이다. 바뀔 때만 설정한다(클립마다 끄고 켜면
        // 클립이 둘인 대상이 매 프레임 꺼졌다 켜져 렌더 집합이 두 번 흔들린다).
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            if ( SequenceTimelineUtilInternal::affectsTarget( item ) == false )
                continue;
            GameObject* pTarget = findTarget( pManager, bindings, item._binding );
            if ( pTarget == nullptr )
                continue;
            const bool bCovered = SequenceTimelineUtilInternal::isTargetCovered( listActive, item._binding );
            if ( pTarget->isActiveSelf() != bCovered )
                pTarget->setActive( bCovered );
        }

        if ( asset.hasCameraCut() )
            SequenceTimelineUtilInternal::applyCameraCut( pManager, asset, bindings, frame, inoutCameraCut );

        const float32 keyFrame = static_cast<float32>( frame );
        for ( const SequenceKeyTrack& track : asset._listTrack )
        {
            GameObject* pTarget = findTarget( pManager, bindings, track._binding );
            if ( pTarget == nullptr )
                continue;
            const SequenceAsset::TrackTypeInfo* const pInfo = SequenceAsset::findTrackTypeInfo( track._type );
            if ( pInfo != nullptr )
                pInfo->_pHandler->_pApply( pTarget, track, keyFrame );
        }
    }

    void SequenceTimelineUtil::appendCrossedEvents( const SequenceAsset& asset, const PlaybackSegment<int32>& segment, vector<const SequenceTrackItem*>* pOutListCrossedEvent )
    {
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            if ( SequenceTimelineUtilInternal::shouldFireOnCross( item ) == false || segment.hasCrossed( item._start ) == false )
                continue;
            if ( pOutListCrossedEvent != nullptr )
                pOutListCrossedEvent->push_back( &item );
            SW_LOG_INFO_ID( "SequenceTimeline.SequenceEvent", "Sequence event %# on binding %#%#", item._name.c_str(), item._binding, segment.isForward() ? "" : " (backwards)" );
        }
    }

    void SequenceTimelineUtil::applyPlayback( GameObjectManager* pManager, const SequenceAsset& asset, const SequencePlaybackStep& step, const SequenceBindingView& bindings, Subscription& inoutCameraCut,
                                              vector<const SequenceTrackItem*>* pOutListCrossedEvent )
    {
        if ( pOutListCrossedEvent != nullptr )
            pOutListCrossedEvent->clear();
        applyFrame( pManager, asset, bindings, step._frame, inoutCameraCut );
        for ( uint32 segmentIndex = 0; segmentIndex < step._segmentCount; ++segmentIndex )
        {
            appendCrossedEvents( asset, step._arrSegment[segmentIndex], pOutListCrossedEvent );
        }
    }

    GameObject* SequenceTimelineUtil::findTarget( GameObjectManager* pManager, const SequenceBindingView& bindings, uint32 bindingID )
    {
        if ( pManager == nullptr || bindingID == kSequenceNoBinding )
            return nullptr;
        const GameObjectHandle handle = bindings.findHandle( bindingID );
        return handle.isValid() ? pManager->resolveGameObject( handle ) : nullptr;
    }

    void SequenceTimelineUtil::collectUnboundBindings( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, vector<uint32>& outListBindingID )
    {
        outListBindingID.clear();
        vector<uint32> listUsed;
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            listUsed.push_back( item._binding );
        }
        for ( const SequenceKeyTrack& track : asset._listTrack )
        {
            listUsed.push_back( track._binding );
        }
        VectorUtil::sortUnique( listUsed );
        for ( const uint32 bindingID : listUsed )
        {
            const bool bFilledBySequence = bindingID == kSequenceNoBinding || asset.findSpawnItem( bindingID ) != nullptr;
            if ( bFilledBySequence == false && findTarget( pManager, bindings, bindingID ) == nullptr )
                outListBindingID.push_back( bindingID );
        }
    }

    bool SequenceTimelineUtil::readProperty( GameObject* pTarget, const SequenceKeyTrack& track, Component*& pOutComponent, string_view& outPath, AnimatedValue& outValue )
    {
        pOutComponent = nullptr;
        string_view path; // 프레임마다 트랙마다 불린다 — 잘라낸 사본 문자열을 만들지 않는다
        Component*  pComponent = pTarget != nullptr ? AnimatedPropertyUtil::findComponent( *pTarget, track._propertyPath, path ) : nullptr;
        if ( pComponent == nullptr || pComponent->readAnimatedValue( path, outValue ) == false )
            return false;
        pOutComponent = pComponent;
        outPath       = path;
        return true;
    }

    bool SequenceTimelineUtil::readTrackValues( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutArrValue, uint32 valueCapacity )
    {
        // 트랜스폼 · 렌즈는 채널 목록이 아니라 종류가 정한 수를 쓴다(프로퍼티는 목록 수).
        const size_t requiredCount         = MathUtil::max( track._listChannel.size(), static_cast<size_t>( SequenceKeyTrack::getChannelCount( track._type ) ) );
        const bool   bInvalidSampleRequest = pTarget == nullptr || pOutArrValue == nullptr || valueCapacity < requiredCount;
        if ( bInvalidSampleRequest )
            return false;
        const SequenceAsset::TrackTypeInfo* const pInfo = SequenceAsset::findTrackTypeInfo( track._type );
        return pInfo != nullptr && pInfo->_pHandler->_pRead( pTarget, track, pOutArrValue );
    }

    void SequenceTimelineUtil::applySpans( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, float32 framesPerSecond,
                                           float32 playRate, vector<SequenceSpanState>& inoutListSpan, vector<const SequenceTrackItem*>* pOutListEntered )
    {
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem&    item  = asset._listItem[itemIndex];
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo == nullptr || pInfo->_pSpanHandler == nullptr )
                continue;
            const SequenceSpanHandler& handler = *pInfo->_pSpanHandler;
            SequenceSpanState*         pState  = SequenceTimelineUtilInternal::findSpan( inoutListSpan, itemIndex );
            const bool                 bInside = item.containsFrame( frame );
            const bool                 bWas    = pState != nullptr && pState->_bInside == SW_TRUE;
            if ( bInside == false && bWas == false )
                continue;
            GameObject* pTarget = findTarget( pManager, bindings, item._binding );
            // 대상이 필요한 항목인데 묶이지 않았으면 들어가지 않는다(재생은 시작 때 누락을 오류로 멈춘다).
            const bool bEntering      = bInside && bWas == false;
            const bool bTargetMissing = item._binding != kSequenceNoBinding && pTarget == nullptr;
            if ( bEntering && bTargetMissing )
                continue;
            if ( pState == nullptr )
            {
                inoutListSpan.emplace_back( itemIndex );
                pState = &inoutListSpan.back();
            }
            const SequenceSpanHandler::Context context =
                SequenceTimelineUtilInternal::makeSpanContext( pManager, asset, item, pTarget, *pState, framesPerSecond, playRate, frame );
            if ( bInside && bWas == false )
            {
                pState->_bInside = SW_TRUE;
                if ( handler._pEnter != nullptr )
                    handler._pEnter( context );
                if ( pOutListEntered != nullptr )
                    pOutListEntered->push_back( &item );
            }
            if ( bInside && handler._pUpdate != nullptr )
                handler._pUpdate( context );
            if ( bInside == false && bWas )
            {
                if ( handler._pExit != nullptr )
                    handler._pExit( context );
                pState->_bInside = SW_FALSE;
            }
        }
    }

    void SequenceTimelineUtil::releaseSpans( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, float32 framesPerSecond, float32 playRate,
                                             vector<SequenceSpanState>& inoutListSpan )
    {
        for ( SequenceSpanState& state : inoutListSpan )
        {
            const bool bLive = state._bInside == SW_TRUE && state._itemIndex < asset._listItem.size();
            if ( bLive == false )
                continue;
            const SequenceTrackItem&    item      = asset._listItem[state._itemIndex];
            const SequenceItemTypeInfo* pInfo     = SequenceAsset::findItemTypeInfo( item._type );
            const bool                  bHasLeave = pInfo != nullptr && pInfo->_pSpanHandler != nullptr && pInfo->_pSpanHandler->_pExit != nullptr;
            if ( bHasLeave == false )
                continue;
            pInfo->_pSpanHandler->_pExit( SequenceTimelineUtilInternal::makeSpanContext( pManager, asset, item, findTarget( pManager, bindings, item._binding ), state,
                                                                                         framesPerSecond, playRate, item._end + 1 ) );
        }
        inoutListSpan.clear();
    }

    Duration SequenceTimelineUtil::toWallSeconds( int32 frames, float32 framesPerSecond, float32 playRate )
    {
        SW_ASSERT( framesPerSecond > 0.0f && playRate != 0.0f );
        return Duration::fromSeconds( static_cast<float32>( frames ) / ( framesPerSecond * MathUtil::abs( playRate ) ) );
    }

    void SequenceTimelineUtil::captureRestoreState( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, vector<SequenceRestoreEntry>& outListRestore )
    {
        outListRestore.clear();
        for ( uint32 itemIndex = 0; itemIndex < static_cast<uint32>( asset._listItem.size() ); ++itemIndex )
        {
            const SequenceTrackItem& item = asset._listItem[itemIndex];
            if ( SequenceTimelineUtilInternal::affectsTarget( item ) == false )
                continue;
            const GameObject* pTarget = findTarget( pManager, bindings, item._binding );
            if ( pTarget == nullptr )
                continue;
            SequenceRestoreEntry entry;
            entry._sourceIndex = itemIndex;
            entry._bActive     = pTarget->isActiveSelf() ? SW_TRUE : SW_FALSE;
            outListRestore.push_back( entry );
        }
        for ( uint32 trackIndex = 0; trackIndex < static_cast<uint32>( asset._listTrack.size() ); ++trackIndex )
        {
            const SequenceKeyTrack& track = asset._listTrack[trackIndex];
            SequenceRestoreEntry    entry;
            entry._sourceIndex    = trackIndex;
            entry._bFromTrack     = SW_TRUE;
            GameObject*   pTarget = findTarget( pManager, bindings, track._binding );
            Component*    pComponent{ nullptr };
            string_view   path;
            AnimatedValue value{};
            if ( track._type == SequenceTrackType::Property && readProperty( pTarget, track, pComponent, path, value ) )
                entry._bUnset = value._bUnset ? SW_TRUE : SW_FALSE;
            if ( readTrackValues( pTarget, track, entry._arrValue, kSequenceMaxChannelCount ) )
                outListRestore.push_back( entry );
        }
    }

    void SequenceTimelineUtil::applyRestoreState( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, const vector<SequenceRestoreEntry>& listRestore )
    {
        // 거꾸로 돈다 — 같은 대상을 두 트랙이 몰았으면 먼저 기억한 값(재생 전의 값)이 마지막에 남는다.
        for ( auto it = listRestore.rbegin(); it != listRestore.rend(); ++it )
        {
            const SequenceRestoreEntry& entry = *it;
            if ( entry._bFromTrack == SW_TRUE )
            {
                if ( entry._sourceIndex < asset._listTrack.size() )
                {
                    const SequenceKeyTrack& track   = asset._listTrack[entry._sourceIndex];
                    GameObject*             pTarget = findTarget( pManager, bindings, track._binding );
                    if ( entry._bUnset == SW_TRUE )
                        SequenceTimelineUtilInternal::clearProperty( pTarget, track ); // 재생 전에 덮어쓰지 않던 값은 덮어쓰기를 지운다
                    else
                        SequenceTimelineUtilInternal::writeTrackValues( pTarget, track, entry._arrValue );
                }
                continue;
            }
            if ( entry._sourceIndex >= asset._listItem.size() )
                continue;
            GameObject* pTarget = findTarget( pManager, bindings, asset._listItem[entry._sourceIndex]._binding );
            const bool  bActive = entry._bActive == SW_TRUE;
            if ( pTarget != nullptr && pTarget->isActiveSelf() != bActive )
                pTarget->setActive( bActive );
        }
    }

    void SequenceTimelineUtil::collectPlaybackCameraSignals( const SequenceAsset& asset, const SequencePlaybackStep& step, vector<SequenceCameraSignal>& outListSignal )
    {
        const SequenceTrackItem* pPreviousCut = step._type == SequencePlaybackStepType::Start ? nullptr : asset.findCameraCut( step._previousFrame );
        for ( uint32 segmentIndex = 0; segmentIndex < step._segmentCount; ++segmentIndex )
        {
            // 구간이 둘이면 첫 구간 끝(되감거나 꺾인 끝)의 컷을 지나 이어진다.
            // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): `_segmentCount` 는 `SequencePlaybackStep::addSegment` 만 올리고 `kMaxSegmentCount` 에서 멈춘다
            const SequencePlaybackSegment& segment = step._arrSegment[segmentIndex];
            const bool                     bLast   = segmentIndex + 1 == step._segmentCount;
            const SequenceTrackItem*       pCut    = asset.findCameraCut( bLast ? step._frame : segment._to );
            appendCutSignals( asset, pCut, pPreviousCut, segment.isForward() || segment._from == segment._to, outListSignal );
            appendCrossingSignals( asset, segment, outListSignal );
            pPreviousCut = pCut;
        }
        if ( step._segmentCount == 0 )
            appendCutSignals( asset, asset.findCameraCut( step._frame ), pPreviousCut, true, outListSignal );
    }

    void SequenceTimelineUtil::appendCutSignals( const SequenceAsset& asset, const SequenceTrackItem* pCut, const SequenceTrackItem* pPreviousCut, bool bForward,
                                                 vector<SequenceCameraSignal>& outListSignal )
    {
        // 컷이 바뀌었는가 — 덮는 컷이 이전에 덮던 컷과 다르다.
        if ( pCut != nullptr && pCut != pPreviousCut )
        {
            SequenceCameraSignal signal;
            signal._item = *pCut;
            // 앞 컷에서 섞어 들어온다 — 정방향이면 구간 머리(Ease In), 역방향이면 꼬리(Ease Out)로 들어온다. 첫 컷은 시네마틱 시작이 게임 화면에서 섞는다.
            signal._blendFrames = pPreviousCut != nullptr ? ( bForward ? pCut->_easeInFrames : pCut->_easeOutFrames ) : 0;
            signal._blendCurve  = bForward ? pCut->_easeInCurve : pCut->_easeOutCurve;
            signal._type        = SequenceCameraSignalType::CutBegin;
            outListSignal.push_back( signal );
        }
        if ( pCut != nullptr && pPreviousCut == nullptr )
        {
            SequenceCameraSignal signal;
            signal._item  = *pCut;
            signal._blend = asset._cameraBlendIn;
            signal._type  = SequenceCameraSignalType::CinematicBegin;
            outListSignal.push_back( signal );
        }
        if ( pCut == nullptr && pPreviousCut != nullptr )
        {
            SequenceCameraSignal signal;
            signal._item  = *pPreviousCut;
            signal._blend = asset._cameraBlendOut;
            signal._type  = SequenceCameraSignalType::CinematicEnd;
            outListSignal.push_back( signal );
        }
    }

    void SequenceTimelineUtil::appendCrossingSignals( const SequenceAsset& asset, const PlaybackSegment<int32>& segment, vector<SequenceCameraSignal>& outListSignal )
    {
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo == nullptr )
                continue;
            // 대기 뷰 — 정방향 구간에서 컷 시작 프리롤 프레임 전을 지났고 컷은 아직 시작하지 않았다.
            const int32 prerollFrames = pInfo->_bCutsCamera ? asset.getPrerollFrames( item ) : 0;
            const bool  bBeforeCut    = segment.isForward() && segment._to < item._start;
            const bool  bPrewarm      = prerollFrames > 0 && bBeforeCut && segment.hasCrossed( item._start - prerollFrames );
            if ( bPrewarm )
            {
                SequenceCameraSignal signal;
                signal._item        = item;
                signal._framesUntil = item._start - segment._to;
                signal._type        = SequenceCameraSignalType::CutPrewarm;
                outListSignal.push_back( signal );
            }
            // 흔들림 — 시작 문턱을 이번 구간에 지났다(어느 방향이든).
            if ( pInfo->_bShakesCamera && segment.hasCrossed( item._start ) )
            {
                SequenceCameraSignal signal;
                signal._item = item;
                signal._type = SequenceCameraSignalType::Shake;
                outListSignal.push_back( signal );
            }
        }
    }
} // namespace sw
