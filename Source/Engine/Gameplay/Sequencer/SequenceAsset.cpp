#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Gameplay/Sequencer/SequencePlayback.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Rendering/Graphics/View/CameraFieldOfView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        constexpr uint16 kFieldBinding = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Binding );
        constexpr uint16 kFieldPrefab  = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Prefab );
        constexpr uint16 kFieldPreset  = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Preset );
        constexpr uint16 kFieldClip    = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Clip );
        constexpr uint16 kFieldSound   = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Sound );
        constexpr uint16 kFieldText    = SequenceItemTypeInfo::makeSequenceFieldBit( SequenceItemField::Text );

        /** @brief 칸 하나의 PROPERTY 이름과, 글(`string`)로 든 칸이면 그 멤버입니다(바인딩은 번호, 프리팹은 에셋 참조라 nullptr). */
        struct SequenceItemFieldRow
        {
            const utf8* _pPropertyName;
            string SequenceTrackItem::* _pText;
        };

        /** @brief 칸 표입니다. 칸마다 한 줄이라 글 칸을 더할 때 고치는 곳은 열거자와 이 줄이다. */
        constexpr auto kArrSequenceItemRow = EnumArray<SequenceItemField, SequenceItemFieldRow>::makeKeyed( {
            {SequenceItemField::Binding,                    { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _binding ), nullptr }},
            { SequenceItemField::Prefab,                { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _spawnPrefab ), nullptr }},
            { SequenceItemField::Preset, { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _preset ), &SequenceTrackItem::_preset }},
            {   SequenceItemField::Clip,     { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _clip ), &SequenceTrackItem::_clip }},
            {  SequenceItemField::Sound,   { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _sound ), &SequenceTrackItem::_sound }},
            {   SequenceItemField::Text,     { SW_PROPERTY_NAME_TEXT( SequenceTrackItem, _text ), &SequenceTrackItem::_text }},
        } );

        /**
         * @brief 항목 종류 표입니다. 종류마다 한 줄이고 순서는 `SequenceItemType` 값 순서입니다. 종류의 칸 · 재생 동작 · 색은 이 줄이 전부다.
         * @details 칸: 필수(`_requiredProperties`)는 비면 읽기 오류, 허용(`_allowedProperties`) 밖의 칸이 차 있어도 읽기 오류다 — 다른 종류의 칸이 남은 파일은 무엇을 뜻하는지 모른다.
         *          이벤트는 대상이 없어도 된다(알림만 한다). 소리는 대상이 없으면 화면 소리다. 자막은 대상 바인딩의 표시 이름이 화자다(없으면 화자 없이).
         *          구간 처리기가 있는 종류는 재생 · 미리보기가 들어가기 · 머물기 · 나가기를 그 처리기로 돈다(`SequencePlayback::apply`) — 새 구간 종류는 처리기 하나와 이 줄 하나다.
         */
        constexpr auto kArrSequenceItemTypeInfo = EnumArray<SequenceItemType, SequenceItemTypeInfo>::makeKeyed( {
            // 종류, 색, 필수 칸, 허용 칸, 구간 처리기, 대상 켬, 지날 때 알림, 컷, 흔들림, 스폰, 섞임
            {       SequenceItemType::Clip,                                                       { SequenceItemType::Clip, 0xFF80AA80u, kFieldBinding, kFieldBinding, nullptr, true, false, false, false, false, false }},
            {      SequenceItemType::Event,                                                                 { SequenceItemType::Event, 0xFF8080AAu, 0u, kFieldBinding, nullptr, false, true, false, false, false, false }},
            {  SequenceItemType::CameraCut,                                    { SequenceItemType::CameraCut, 0xFFAA80AAu, kFieldBinding, kFieldBinding | kFieldPreset, nullptr, false, false, true, false, false, true }},
            {SequenceItemType::CameraShake,                                                { SequenceItemType::CameraShake, 0xFF80A0C0u, kFieldBinding, kFieldBinding, nullptr, false, false, false, true, false, false }},
            {      SequenceItemType::Spawn,                        { SequenceItemType::Spawn, 0xFF80C0A0u, kFieldBinding | kFieldPrefab, kFieldBinding | kFieldPrefab, nullptr, false, false, false, false, true, false }},
            { SequenceItemType::Appearance,                   { SequenceItemType::Appearance, 0xFFC0A070u, kFieldBinding | kFieldPreset, kFieldBinding | kFieldPreset, nullptr, false, true, false, false, false, false }},
            {  SequenceItemType::Animation, { SequenceItemType::Animation, 0xFFA0A060u, kFieldBinding | kFieldClip, kFieldBinding | kFieldClip, &kSequenceAnimationSpanHandler, false, false, false, false, false, true }},
            {      SequenceItemType::Audio,                      { SequenceItemType::Audio, 0xFF6080C0u, kFieldSound, kFieldBinding | kFieldSound, &kSequenceAudioSpanHandler, false, false, false, false, false, false }},
            {   SequenceItemType::Subtitle,                  { SequenceItemType::Subtitle, 0xFFB0B0B0u, kFieldText, kFieldBinding | kFieldText, &kSequenceSubtitleSpanHandler, false, false, false, false, false, false }},
        } ); // SequenceItemType 를 늘리고 줄을 잊거나 순서를 틀리면 EnumArray::makeKeyed 이 컴파일을 멈춘다

        /** @brief 종류 표가 값 순서이고 필수 칸이 허용 칸 안인지 확인합니다. `findItemTypeInfo` 가 값으로 바로 찾습니다. */
        constexpr bool isTypeTableOrdered()
        {
            for ( const SequenceItemType type : EnumRange<SequenceItemType>{} )
            {
                const SequenceItemTypeInfo& info = kArrSequenceItemTypeInfo[type];
                if ( info._type != type || ( info._requiredProperties & ~info._allowedProperties ) != 0 )
                    return false;
            }
            return true;
        }

        static_assert( isTypeTableOrdered(), "kArrSequenceItemTypeInfo must be ordered by SequenceItemType and its required fields must be allowed" );

        /** @brief 키 트랙 종류 표입니다. 종류마다 한 줄이고 순서는 `SequenceTrackType` 값 순서입니다(언리얼 Sequencer 의 트랙 에디터 등록 한 줄에 해당). */
        constexpr auto kArrSequenceTrackTypeInfo = EnumArray<SequenceTrackType, SequenceAsset::TrackTypeInfo>::makeKeyed( {
            // 종류, 채널 수, 새 이름 머리, 대상 경로를 쓴다, 채널 이름, 값 처리기
            { SequenceTrackType::Transform, { SequenceTrackType::Transform, kSequenceTransformChannelCount, "Transform", false, kArrSequenceTransformChannelName, &kSequenceTransformTrackHandler }},
            {  SequenceTrackType::Property,                                                           { SequenceTrackType::Property, 1, "Property", true, nullptr, &kSequencePropertyTrackHandler }},
            {   SequenceTrackType::RigSlot,                                                             { SequenceTrackType::RigSlot, 1, "Rig Slot", true, nullptr, &kSequenceRigSlotTrackHandler }},
            {SequenceTrackType::CameraLens,                    { SequenceTrackType::CameraLens, kSequenceLensChannelCount, "Lens", false, kArrSequenceLensChannelName, &kSequenceLensTrackHandler }},
        } ); // SequenceTrackType 를 늘리고 줄을 잊거나 순서를 틀리면 EnumArray::makeKeyed 이 컴파일을 멈춘다

        /** @brief 트랙 종류 표가 값 순서이고 채널 수가 값 버퍼 안인지 확인합니다. */
        constexpr bool isTrackTypeTableOrdered()
        {
            for ( const SequenceTrackType type : EnumRange<SequenceTrackType>{} )
            {
                const SequenceAsset::TrackTypeInfo& info                 = kArrSequenceTrackTypeInfo[type];
                const bool                          bChannelCountInvalid = info._channelCount == 0 || info._channelCount > kSequenceMaxChannelCount;
                if ( info._type != type || bChannelCountInvalid )
                    return false;
            }
            return true;
        }

        static_assert( isTrackTypeTableOrdered(), "kArrSequenceTrackTypeInfo must be ordered by SequenceTrackType with 1..kSequenceMaxChannelCount channels" );

        /** @brief 프레임 번호가 `kSequenceFrameLimit` 밖이면 오류를 적고 false 입니다(@p pWhat 은 칸 이름). */
        bool validateFrameLimit( float64 frame, ValidationContext& context, const utf8* pWhat )
        {
            const float64 limit = static_cast<float64>( kSequenceFrameLimit );
            if ( -limit <= frame && frame <= limit )
                return true;
            context.addError( "Sequence.FrameOutOfRange", "%# %# is outside +-%# frames", pWhat, frame, kSequenceFrameLimit );
            return false;
        }

        /** @brief 목록 @p pWhat 의 수가 상한을 넘으면 오류를 적고 false 입니다. */
        bool validateCount( size_t count, uint32 limit, ValidationContext& context, const utf8* pWhat )
        {
            if ( count <= limit )
                return true;
            context.addError( "Sequence.TooManyEntries", "%# has %# entries - at most %#", pWhat, count, limit );
            return false;
        }

        /** @brief 바인딩 표(유일 · 0 아님 · `_nextBindingID` 아래)를 보고, 있는 id 를 @p outUniqueID 에 채웁니다. 항목 · 트랙의 바인딩 검사가 이 집합을 본다(항목마다 표를 훑지 않는다). */
        void validateBindings( const SequenceAsset& asset, ValidationContext& context, unordered_set<uint32>& outUniqueID )
        {
            for ( const SequenceBinding& binding : asset._listBinding )
            {
                if ( binding._id == kSequenceNoBinding || binding._id >= asset._nextBindingID )
                    context.addError( "SequenceAsset.BindingIDRange", "binding '%#' id %# must be 1 or more and below _nextBindingID %#", binding._name, binding._id, asset._nextBindingID );
                if ( outUniqueID.insert( binding._id ).second == false )
                    context.addError( "SequenceAsset.BindingIDDuplicate", "binding id %# appears twice ('%#')", binding._id, binding._name );
            }
        }

        /** @brief 항목 하나의 구간을 봅니다. 한도 밖 · 거꾸로인 구간은 그 뒤 검사의 뺄셈을 믿을 수 없어 거기서 멈춘다. */
        void validateItemFrames( const SequenceAsset& asset, const SequenceTrackItem& item, ValidationContext& context )
        {
            const bool bStartInLimit = validateFrameLimit( item._start, context, "_start" );
            const bool bEndInLimit   = validateFrameLimit( item._end, context, "_end" );
            if ( bStartInLimit == false || bEndInLimit == false )
                return;
            // 거꾸로인 구간은 어느 프레임도 덮지 않아 조용히 사라지고, 자막 길이가 0 이하가 된다.
            if ( item._end < item._start )
            {
                context.addError( "Sequence.ItemFrameOrder", "item '%#' _end %# is before _start %#", item._name, item._end, item._start );
                return;
            }
            if ( item._start < asset._frameMin || item._end > asset._frameMax )
                context.addError( "Sequence.ItemOutsideSequence", "item '%#' span %#..%# is outside the sequence %#..%#", item._name, item._start, item._end, asset._frameMin, asset._frameMax );
            if ( item.isEaseWithinSpan() == false )
                context.addError( "Sequence.ItemEaseTooLong", "item '%#' ease in %# / ease out %# frames is longer than its span of %# frames", item._name, item._easeInFrames, item._easeOutFrames, item.getMaxEaseFrames() );
        }

        /** @brief 채널 하나의 @p frame 키를 찍습니다(있으면 값만 바꾼다). */
        void setCurveKey( FloatCurve& curve, float32 frame, float32 value )
        {
            for ( FloatCurveKey& key : curve._listKey )
            {
                if ( SequenceKeyTrack::isSameKeyFrame( key._time, frame ) )
                {
                    key._value = value;
                    curve.sortAndComputeAutoTangents();
                    return;
                }
            }
            (void)curve.addKey( frame, value );
        }

        struct SequenceAssetInternal
        {
            static SkeletalAnimatorComponent* findAnimator( const SequenceSpanHandler::Context& context )
            {
                return context._pTarget != nullptr ? context._pTarget->getComponent<SkeletalAnimatorComponent>() : nullptr;
            }

            static void enterAnimation( const SequenceSpanHandler::Context& context )
            {
                SkeletalAnimatorComponent* pAnimator = findAnimator( context );
                if ( pAnimator == nullptr )
                {
                    SW_LOG_ERROR_ID( "SequenceSpan.AnimationNoAnimator", "Sequence animation '%#' - the bound object '%#' has no SkeletalAnimatorComponent", context._pItem->_name,
                                     context._pTarget != nullptr ? context._pTarget->getName().c_str() : "?" );
                    return;
                }
                context._pState->_animatorOverride = pAnimator->openSequencerOverride( context._pState->_overrideID );
                // 클립은 대상 애니메이션 셋의 이름(또는 '/' 가 든 클립 파일 경로)이다 — 애니메이터가 상태 노드를 푸는 규칙과 같다.
                const string clipPath = pAnimator->getClipTable().makeClipPath( hashed_string( context._pItem->_clip.c_str() ) );
                if ( clipPath.empty() == false )
                    context._pState->_clip = SharedAssetCache<AnimationClip>::load( clipPath );
                if ( context._pState->_clip == nullptr )
                {
                    SW_LOG_ERROR_ID( "SequenceSpan.AnimationClipMissing", "Sequence animation '%#' - clip '%#' is not in the bound animation set or could not be read", context._pItem->_name,
                                     context._pItem->_clip );
                }
            }

            static void updateAnimation( const SequenceSpanHandler::Context& context )
            {
                SkeletalAnimatorComponent* pAnimator = findAnimator( context );
                if ( pAnimator == nullptr || context._pState->_clip == nullptr )
                    return;
                // 클립 시각은 시퀀스 초다(재생 속도는 프레임 진행이 이미 반영했다).
                const float32 time = static_cast<float32>( context._frame - context._pItem->_start ) / context._framesPerSecond;
                // 섞임(Ease In · Out)이 세기를 구간 머리 · 꼬리에서 올리고 내린다. 프레임의 값이라 역재생도 같다.
                const float32 easeWeight = context._pItem->computeEaseWeight( context._frame );
                pAnimator->setSequencerOverride( context._pState->_overrideID, context._pState->_clip, time, MathUtil::saturate( context._pItem->_amplitude ) * easeWeight );
            }

            static void exitAnimation( const SequenceSpanHandler::Context& context )
            {
                context._pState->_animatorOverride.reset(); // 이 구간이 연 자리만 — 같은 대상의 다른 구간 · 시퀀스는 그대로 섞는다
                context._pState->_clip.reset();
            }

            /** @brief 시퀀스가 도는 씬이 받은 소리 창구입니다. 없으면(전용 서버 — 오디오를 짓지 않는다 · 하네스) nullptr 입니다. */
            static ISoundPlayer* findSoundPlayer( const SequenceSpanHandler::Context& context )
            {
                return context._pManager != nullptr ? ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( context._pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
            }

            static void enterAudio( const SequenceSpanHandler::Context& context )
            {
                ISoundPlayer* pSound = findSoundPlayer( context );
                if ( pSound == nullptr )
                    return; // 들을 곳이 없는 구성이다
                const hashed_string eventName( context._pItem->_sound.c_str() );
                // 바인딩이 있으면 그 오브젝트의 에미터에서 낸다(에미터가 없으면 창구가 데이터 결함으로 남긴다). 없으면 화면 소리다.
                if ( context._pItem->_binding != kSequenceNoBinding )
                {
                    if ( context._pTarget == nullptr )
                    {
                        SW_LOG_ERROR_ID( "SequenceSpan.AudioNoTarget", "Sequence audio '%#' - the binding resolved to no object", context._pItem->_name );
                        return;
                    }
                    context._pState->_playingID = pSound->postEvent( PostEventDesc{ eventName, {}, context._pTarget } );
                    return;
                }
                context._pState->_playingID = pSound->postEvent( PostEventDesc{ eventName } );
            }

            static void exitAudio( const SequenceSpanHandler::Context& context )
            {
                ISoundPlayer* pSound = findSoundPlayer( context );
                if ( pSound != nullptr )
                    pSound->stop( context._pState->_playingID, ISoundPlayer::kEventFade );
                context._pState->_playingID = SoundPlayingID{};
            }

            static void enterSubtitle( const SequenceSpanHandler::Context& context )
            {
                ISubtitleSink* pSubtitles = engine::EngineScopeUtil::findSubsystem<ISubtitleSink>();
                if ( pSubtitles == nullptr )
                    return;                                                          // 보일 곳이 없는 구성(전용 서버 · 하네스)이다
                const string text = LocalizedMessage( context._pItem->_text ).str(); // 키째 넘긴다 — 보이는 동안 언어를 바꾸면 그 언어로 풀린다
                // 화자는 바인딩의 표시 이름(현지화 키 또는 글)이다 — 씬 오브젝트 이름은 찾기 · 표시에 쓰지 않는다. 바인딩이 없으면 화자 없는 줄이다.
                const SequenceBinding* pBinding = context._pAsset != nullptr ? context._pAsset->findBinding( context._pItem->_binding ) : nullptr;
                const string           speaker  = pBinding != nullptr && pBinding->_name.empty() == false ? LocalizedMessage( pBinding->_name ).str() : string{};
                // 보이는 시간은 벽시계다. 2 배속이면 구간이 반 시간에 지나간다.
                const Duration shownTime         = SequenceTimelineUtil::toWallSeconds( context._pItem->getFrameCount(), context._framesPerSecond, context._playRate );
                context._pState->_subtitleLineID = pSubtitles->postSubtitle( speaker, text, shownTime );
            }

            static void exitSubtitle( const SequenceSpanHandler::Context& context )
            {
                // 구간 끝까지 보였으면 읽기 시간으로 이미 내려갔을 수 있다 — 없는 줄 번호는 받는 쪽이 무시한다. 멈춤 · 되감기 · 건너뛰기에서 줄이 남지 않게 한다.
                ISubtitleSink* pSubtitles = engine::EngineScopeUtil::findSubsystem<ISubtitleSink>();
                if ( pSubtitles != nullptr && context._pState->_subtitleLineID != 0 )
                    pSubtitles->removeSubtitle( context._pState->_subtitleLineID );
                context._pState->_subtitleLineID = 0;
            }

            /** @brief 칸의 PROPERTY 이름(`_spawnPrefab`)입니다. 오류 · 에디터 표식에 씁니다. */
            static const utf8* getFieldPropertyName( SequenceItemField field )
            {
                return kArrSequenceItemRow[field]._pPropertyName;
            }
        };
    } // namespace

    bool SequenceAsset::loadFromAsset( const AssetID& assetID )
    {
        // 빈 id 는 "시퀀스 없음" 이라 읽기 오류로 알리지 않는다. 다른 실패와 같이 에셋은 그대로 둔다(비우려면 `SequenceAsset{}` 를 대입한다).
        if ( assetID.view().empty() )
            return false;
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    bool SequenceAsset::loadFromFile( const DiskPath& diskPath )
    {
        if ( diskPath.empty() )
        {
            *this = SequenceAsset{};
            return false;
        }
        return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, *this );
    }

    bool SequenceAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        return ReflectedXMLFile::saveDesc( absPath, *this );
    }

    bool SequenceAsset::loadFromDetachedText( string_view xml )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xml, "<sequence text>", *this );
    }

    bool SequenceAsset::postLoad( const string_view /*sourceLabel*/ )
    {
        // 커브는 시각 순이어야 한다(`FloatCurve`). 손으로 고친 파일도 같은 순서 · 자동 접선이 되게 다시 센다.
        for ( SequenceKeyTrack& track : _listTrack )
        {
            for ( FloatCurve& channel : track._listChannel )
            {
                channel.sortAndComputeAutoTangents();
            }
        }
        return true;
    }

    void SequenceAsset::validate( ValidationContext& context ) const
    {
        // 상한을 넘는 파일은 아래의 항목 · 트랙 검사까지 가지 않는다.
        const bool bBindingsFit = validateCount( _listBinding.size(), kSequenceMaxBindings, context, "_listBinding" );
        const bool bItemsFit    = validateCount( _listItem.size(), kSequenceMaxItems, context, "_listItem" );
        const bool bTracksFit   = validateCount( _listTrack.size(), kSequenceMaxTracks, context, "_listTrack" );
        const bool bCountsFit   = bBindingsFit && bItemsFit && bTracksFit;
        if ( bCountsFit == false )
            return;
        // 프레임 번호는 `kSequenceFrameLimit` 안이어야 아래의 `+ 1` 과 재생 · 타임라인 쪽의 뺄셈들이 넘치지 않는다.
        validateFrameLimit( _frameMin, context, "_frameMin" );
        validateFrameLimit( _frameMax, context, "_frameMax" );
        validateFrameLimit( _cameraPrerollFrames, context, "_cameraPrerollFrames" );
        unordered_set<uint32> uniqueBindingID;
        validateBindings( *this, context, uniqueBindingID );
        if ( _frameMax <= _frameMin )
            context.addError( "Sequence.FrameOrder", "_frameMax %# must be after _frameMin %#", _frameMax, _frameMin );
        const auto isKnownBinding = [&uniqueBindingID]( uint32 bindingID )
        { return ContainerUtil::contains( uniqueBindingID, bindingID ); };
        for ( const SequenceTrackItem& item : _listItem )
        {
            validateItemFrames( *this, item, context );
            validateFrameLimit( item._prerollFrames, context, "_prerollFrames" );
            if ( item._prerollFrames < SequenceTrackItem::kUseSequencePreroll )
                context.addError( "SequenceAsset.SequenceItemPrerollFramesMust", "item '%#' _prerollFrames %# must be 0 or more (-1: the sequence value)", item._name, item._prerollFrames );
            SequenceItemField            field{}; // 어긋난 칸이 있을 때만 `findFieldIssue` 가 적고 아래가 읽는다
            const SequenceItemFieldIssue issue = item.findFieldIssue( &field );
            switch ( issue )
            {
                case SequenceItemFieldIssue::None:
                {
                    break;
                }
                case SequenceItemFieldIssue::UnknownType:
                {
                    context.addError( "SequenceAsset.SequenceItemNoItem", "item '%#' has no item type", item._name );
                    break;
                }
                case SequenceItemFieldIssue::MissingField:
                case SequenceItemFieldIssue::FieldNotAllowed:
                {
                    context.addError( "SequenceAsset.SequenceItemField", "item '%#' - %# is %# for its type", item._name, SequenceAssetInternal::getFieldPropertyName( field ), issue == SequenceItemFieldIssue::MissingField ? "required" : "not allowed" );
                    break;
                }
            }
            if ( item._binding != kSequenceNoBinding && isKnownBinding( item._binding ) == false )
                context.addError( "SequenceAsset.ItemBindingUnknown", "item '%#' refers to binding %# that the sequence does not have", item._name, item._binding );
        }
        // 스폰 바인딩은 시퀀스가 채운다 — 둘이 같은 바인딩을 스폰하면 어느 오브젝트가 그 바인딩인지 정할 수 없다.
        unordered_set<uint32> uniqueSpawned;
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemTypeInfo* pInfo    = findItemTypeInfo( item._type );
            const bool                  bNoSpawn = pInfo == nullptr || pInfo->_bSpawns == false;
            if ( bNoSpawn || item._binding == kSequenceNoBinding )
                continue;
            if ( uniqueSpawned.insert( item._binding ).second == false )
                context.addError( "SequenceAsset.SpawnBindingTwice", "two spawn items fill binding %# - each spawned object needs its own binding", item._binding );
        }
        for ( const SequenceKeyTrack& track : _listTrack )
        {
            const uint32 channelCount = SequenceKeyTrack::getChannelCount( track._type );
            if ( SequenceKeyTrack::supportsChannelCount( track._type, track._listChannel.size() ) == false )
                context.addError( "SequenceAsset.SequenceTrackNeedsChannel", "track '%#' needs %# channel(s) for its type, has %#", track._name, channelCount, track._listChannel.size() );
            if ( track._binding == kSequenceNoBinding || isKnownBinding( track._binding ) == false )
                context.addError( "SequenceAsset.TrackBindingUnknown", "track '%#' refers to binding %# that the sequence does not have", track._name, track._binding );
            for ( const FloatCurve& channel : track._listChannel )
            {
                if ( validateCount( channel._listKey.size(), kSequenceMaxKeysPerChannel, context, "channel _listKey" ) == false )
                    continue;
                for ( const FloatCurveKey& key : channel._listKey )
                {
                    validateFrameLimit( static_cast<float64>( key._time ), context, "key _time" );
                }
            }
            // 화각 키는 카메라가 받는 범위 안이어야 한다 — 밖이면 재생 중에 카메라가 그 키를 거절해 화면이 키를 따르지 않는다.
            if ( track._type == SequenceTrackType::CameraLens && track._listChannel.size() > kSequenceLensFieldOfView )
            {
                for ( const FloatCurveKey& key : track._listChannel[kSequenceLensFieldOfView]._listKey )
                {
                    if ( CameraFieldOfView::isInRange( key._value ) )
                        continue;
                    context.addError( "Sequence.LensFieldOfViewRange", "track '%#' field of view key %# at frame %# is outside %#..%# radians", track._name, key._value, key._time,
                                      CameraFieldOfView::kMinRadians, CameraFieldOfView::kMaxRadians );
                }
            }
        }
    }

    SequenceItemFieldIssue SequenceTrackItem::findFieldIssue( SequenceItemField* pOutField ) const
    {
        const SequenceItemTypeInfo* pTypeInfo = SequenceAsset::findItemTypeInfo( _type );
        if ( pTypeInfo == nullptr )
            return SequenceItemFieldIssue::UnknownType;
        // 빈 필수 칸을 두면 재생이 조용히 아무것도 하지 않는다(스폰이 만들지 않는다). 남은 다른 종류의 칸은 뜻이 없다.
        for ( const SequenceItemField field : EnumRange<SequenceItemField>{} )
        {
            const bool             bFilled = hasField( field );
            SequenceItemFieldIssue issue   = SequenceItemFieldIssue::None;
            if ( pTypeInfo->needsField( field ) && bFilled == false )
                issue = SequenceItemFieldIssue::MissingField;
            else if ( pTypeInfo->allowsField( field ) == false && bFilled )
                issue = SequenceItemFieldIssue::FieldNotAllowed;
            if ( issue == SequenceItemFieldIssue::None )
                continue;
            if ( pOutField != nullptr )
                *pOutField = field;
            return issue;
        }
        return SequenceItemFieldIssue::None;
    }

    void SequenceTrackItem::setSpan( int32 start, int32 end )
    {
        _start         = start;
        _end           = end;
        _easeInFrames  = MathUtil::clamp( _easeInFrames, 0, MathUtil::max( getMaxEaseFrames(), 0 ) );
        _easeOutFrames = MathUtil::clamp( _easeOutFrames, 0, MathUtil::max( getMaxEaseFrames(), 0 ) );
    }

    float32 SequenceTrackItem::computeEaseWeight( int32 frame ) const
    {
        if ( containsFrame( frame ) == false )
            return 0.0f;
        float32 weight = 1.0f;
        if ( _easeInFrames > 0 )
        {
            BlendCurveDef curveDef{};
            curveDef._curve = _easeInCurve;
            weight *= curveDef.evaluateWeight( static_cast<float32>( frame - _start ) / static_cast<float32>( _easeInFrames ) );
        }
        if ( _easeOutFrames > 0 )
        {
            BlendCurveDef curveDef{};
            curveDef._curve = _easeOutCurve;
            weight *= curveDef.evaluateWeight( static_cast<float32>( _end - frame ) / static_cast<float32>( _easeOutFrames ) );
        }
        return weight;
    }

    bool SequenceTrackItem::hasField( SequenceItemField field ) const
    {
        if ( field == SequenceItemField::Binding )
            return _binding != kSequenceNoBinding;
        return getFieldText( field ).empty() == false;
    }

    string SequenceTrackItem::getFieldText( SequenceItemField field ) const
    {
        if ( field == SequenceItemField::Prefab )
            return _spawnPrefab.path();
        string SequenceTrackItem::* const pText = kArrSequenceItemRow[field]._pText;
        return pText != nullptr ? this->*pText : string{};
    }

    bool SequenceTrackItem::setFieldText( SequenceItemField field, string_view text )
    {
        if ( field == SequenceItemField::Prefab )
            return _spawnPrefab.assign( text );
        string SequenceTrackItem::* const pText = kArrSequenceItemRow[field]._pText;
        if ( pText == nullptr )
            return false;
        this->*pText = text;
        return true;
    }

    string SequenceAsset::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType(), SerializeWriteParams().withoutDefaults() );
    }

    const SequenceItemTypeInfo* SequenceAsset::findItemTypeInfo( SequenceItemType type )
    {
        const int32 typeIndex = static_cast<int32>( type );
        if ( typeIndex < 0 || typeIndex >= static_cast<int32>( SequenceItemType::Count ) )
            return nullptr;
        return &kArrSequenceItemTypeInfo[type];
    }

    const SequenceAsset::TrackTypeInfo* SequenceAsset::findTrackTypeInfo( SequenceTrackType type )
    {
        const int32 typeIndex = static_cast<int32>( type );
        if ( typeIndex < 0 || typeIndex >= static_cast<int32>( SequenceTrackType::Count ) )
            return nullptr;
        return &kArrSequenceTrackTypeInfo[type];
    }

    const SequenceBinding* SequenceAsset::findBinding( uint32 bindingID ) const
    {
        if ( bindingID == kSequenceNoBinding )
            return nullptr;
        return VectorUtil::findBy<&SequenceBinding::_id>( _listBinding, bindingID );
    }

    uint32 SequenceAsset::addBinding( string_view name )
    {
        SequenceBinding binding{};
        binding._id   = _nextBindingID;
        binding._name = string{ name };
        ++_nextBindingID;
        _listBinding.push_back( std::move( binding ) );
        return _listBinding.back()._id;
    }

    uint32 SequenceAsset::countBindingUses( uint32 bindingID ) const
    {
        uint32 useCount = 0;
        for ( const SequenceTrackItem& item : _listItem )
        {
            useCount += item._binding == bindingID ? 1u : 0u;
        }
        for ( const SequenceKeyTrack& track : _listTrack )
        {
            useCount += track._binding == bindingID ? 1u : 0u;
        }
        return useCount;
    }

    const SequenceTrackItem* SequenceAsset::findSpawnItem( uint32 bindingID ) const
    {
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemTypeInfo* pInfo      = findItemTypeInfo( item._type );
            const bool                  bSpawnType = pInfo != nullptr && pInfo->_bSpawns;
            if ( bSpawnType && item._binding == bindingID )
                return &item;
        }
        return nullptr;
    }

    bool SequenceAsset::hasCameraCut() const
    {
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemTypeInfo* pInfo = findItemTypeInfo( item._type );
            if ( pInfo != nullptr && pInfo->_bCutsCamera )
                return true;
        }
        return false;
    }

    const SequenceTrackItem* SequenceAsset::findCameraCut( int32 frame ) const
    {
        const SequenceTrackItem* pCut = nullptr;
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemTypeInfo* pInfo            = findItemTypeInfo( item._type );
            const bool                  bNotCuttingFrame = pInfo == nullptr || pInfo->_bCutsCamera == false || item.containsFrame( frame ) == false;
            if ( bNotCuttingFrame )
                continue;
            if ( pCut == nullptr || item._start >= pCut->_start )
                pCut = &item;
        }
        return pCut;
    }

    int32 SequenceAsset::getPrerollFrames( const SequenceTrackItem& item ) const
    {
        return item._prerollFrames >= 0 ? item._prerollFrames : _cameraPrerollFrames;
    }

    void SequenceAsset::collectActiveItems( int32 frame, vector<const SequenceTrackItem*>& outListItem ) const
    {
        outListItem.clear();
        for ( const SequenceTrackItem& item : _listItem )
        {
            if ( item.containsFrame( frame ) )
                outListItem.push_back( &item );
        }
    }

    uint32 SequenceKeyTrack::getChannelCount( SequenceTrackType type )
    {
        const SequenceAsset::TrackTypeInfo* pInfo = SequenceAsset::findTrackTypeInfo( type );
        return pInfo != nullptr ? pInfo->_channelCount : 0;
    }

    bool SequenceKeyTrack::isSameKeyFrame( float32 left, float32 right )
    {
        return MathUtil::abs( left - right ) < kSequenceKeyFrameTolerance;
    }

    bool SequenceKeyTrack::supportsChannelCount( const SequenceTrackType type, const size_t channelCount )
    {
        if ( type == SequenceTrackType::Property )
            return 1 <= channelCount && channelCount <= kSequencePropertyChannelLimit;
        return channelCount != 0 && channelCount == getChannelCount( type );
    }

    const utf8* SequenceKeyTrack::getChannelName( uint32 channelIndex ) const
    {
        if ( channelIndex >= _listChannel.size() )
            return "?";
        const SequenceAsset::TrackTypeInfo* pInfo           = SequenceAsset::findTrackTypeInfo( _type );
        const bool                          bHasChannelName = pInfo != nullptr && pInfo->_pArrChannelName != nullptr && channelIndex < pInfo->_channelCount;
        if ( bHasChannelName )
            return pInfo->_pArrChannelName[channelIndex];
        // 성분이 여럿인 프로퍼티는 성분 이름이 줄을 가른다.
        if ( _listChannel.size() > 1 && channelIndex < kSequencePropertyChannelLimit )
            return kArrSequencePropertyComponentName[channelIndex];
        return _propertyPath.empty() ? "Value" : _propertyPath.c_str();
    }

    void SequenceKeyTrack::fitChannelsToType()
    {
        const uint32 channelCount = getChannelCount( _type );
        if ( channelCount != 0 && supportsChannelCount( _type, _listChannel.size() ) == false )
            _listChannel.resize( channelCount );
    }

    bool SequenceKeyTrack::setKey( float32 frame, span<const float32> listValue )
    {
        if ( listValue.size() != _listChannel.size() )
            return false;
        for ( size_t channelIndex = 0; channelIndex < listValue.size(); ++channelIndex )
        {
            setCurveKey( _listChannel[channelIndex], frame, listValue[channelIndex] );
        }
        return true;
    }

    bool SequenceKeyTrack::setChannelKey( uint32 channelIndex, float32 frame, float32 value )
    {
        if ( channelIndex >= _listChannel.size() )
            return false;
        setCurveKey( _listChannel[channelIndex], frame, value );
        return true;
    }

    bool SequenceKeyTrack::removeKeysAt( float32 frame )
    {
        bool bRemoved = false;
        for ( FloatCurve& channel : _listChannel )
        {
            const size_t removeCount = VectorUtil::removeIf( channel._listKey, [frame]( const FloatCurveKey& key )
            { return isSameKeyFrame( key._time, frame ); } );
            if ( removeCount > 0 )
            {
                bRemoved = true;
                channel.sortAndComputeAutoTangents();
            }
        }
        return bRemoved;
    }

    bool SequenceKeyTrack::moveKeysAt( float32 fromFrame, float32 toFrame )
    {
        if ( isSameKeyFrame( fromFrame, toFrame ) )
            return false;
        bool bMoved = false;
        for ( FloatCurve& channel : _listChannel )
        {
            const auto itFrom = std::find_if( channel._listKey.begin(), channel._listKey.end(), [fromFrame]( const FloatCurveKey& key )
            { return isSameKeyFrame( key._time, fromFrame ); } );
            if ( itFrom == channel._listKey.end() )
                continue;
            FloatCurveKey moved = *itFrom;
            moved._time         = toFrame;
            channel._listKey.erase( itFrom );
            // 놓은 자리의 키는 옮긴 키가 덮는다.
            (void)VectorUtil::removeIf( channel._listKey, [toFrame]( const FloatCurveKey& key )
            { return isSameKeyFrame( key._time, toFrame ); } );
            channel._listKey.push_back( moved );
            channel.sortAndComputeAutoTangents();
            bMoved = true;
        }
        return bMoved;
    }

    bool SequenceKeyTrack::hasKeyAt( float32 frame ) const
    {
        for ( uint32 channelIndex = 0; channelIndex < _listChannel.size(); ++channelIndex )
        {
            if ( findChannelKey( channelIndex, frame ).has_value() )
                return true;
        }
        return false;
    }

    void SequenceKeyTrack::collectKeyFrames( vector<float32>& outListFrame ) const
    {
        outListFrame.clear();
        for ( const FloatCurve& channel : _listChannel )
        {
            for ( const FloatCurveKey& key : channel._listKey )
            {
                outListFrame.push_back( key._time );
            }
        }
        VectorUtil::sort( outListFrame );
        // 채널마다 같은 프레임에 찍힌 키는 키 프레임 하나다.
        const auto itUnique = std::unique( outListFrame.begin(), outListFrame.end(), &SequenceKeyTrack::isSameKeyFrame );
        outListFrame.erase( itUnique, outListFrame.end() );
    }

    optional<float32> SequenceKeyTrack::evaluateChannel( uint32 channelIndex, float32 frame ) const
    {
        if ( channelIndex >= _listChannel.size() )
            return nullopt;
        return _listChannel[channelIndex].evaluate( frame );
    }

    optional<uint32> SequenceKeyTrack::findChannelKey( uint32 channelIndex, float32 frame ) const
    {
        if ( channelIndex >= _listChannel.size() )
            return nullopt;
        const vector<FloatCurveKey>& listKey = _listChannel[channelIndex]._listKey;
        for ( size_t keyIndex = 0; keyIndex < listKey.size(); ++keyIndex )
        {
            if ( isSameKeyFrame( listKey[keyIndex]._time, frame ) )
                return static_cast<uint32>( keyIndex );
        }
        return nullopt;
    }

    const SequenceSpanHandler kSequenceAnimationSpanHandler{ &SequenceAssetInternal::enterAnimation, &SequenceAssetInternal::updateAnimation, &SequenceAssetInternal::exitAnimation };
    const SequenceSpanHandler kSequenceAudioSpanHandler{ &SequenceAssetInternal::enterAudio, nullptr, &SequenceAssetInternal::exitAudio };
    const SequenceSpanHandler kSequenceSubtitleSpanHandler{ &SequenceAssetInternal::enterSubtitle, nullptr, &SequenceAssetInternal::exitSubtitle };

    SW_ASSET_TYPE( SequenceAsset, SequenceAsset::kAssetType );
} // namespace sw
