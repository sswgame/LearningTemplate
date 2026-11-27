#include "pch.h"

#include "Engine/Sequencer/SequenceAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemScope.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Presentation/ISoundPlayer.h"
#include "Engine/Presentation/ISubtitleSink.h"
#include "Engine/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        constexpr uint16 kFieldBinding  = makeSequenceFieldBit( SequenceItemField::Binding );
        constexpr uint16 kFieldPrefab   = makeSequenceFieldBit( SequenceItemField::Prefab );
        constexpr uint16 kFieldPreset   = makeSequenceFieldBit( SequenceItemField::Preset );
        constexpr uint16 kFieldScenario = makeSequenceFieldBit( SequenceItemField::Scenario );
        constexpr uint16 kFieldClip     = makeSequenceFieldBit( SequenceItemField::Clip );
        constexpr uint16 kFieldSound    = makeSequenceFieldBit( SequenceItemField::Sound );
        constexpr uint16 kFieldText     = makeSequenceFieldBit( SequenceItemField::Text );

        /**
         * @brief 항목 종류 표입니다. 종류마다 한 줄이고 순서는 `SequenceItemKind` 값 순서입니다. 종류의 칸 · 재생 동작 · 색은 이 줄이 전부다.
         * @details 칸: 필수(`_requiredProperties`)는 비면 읽기 오류, 허용(`_allowedProperties`) 밖의 칸이 차 있어도 읽기 오류다 — 다른 종류의 칸이 남은 파일은 무엇을 뜻하는지 모른다.
         *          이벤트 · 시나리오는 대상이 없어도 된다(알림만 한다). 소리는 대상이 없으면 화면 소리다. 자막은 대상 바인딩의 표시 이름이 화자다(없으면 화자 없이).
         *          구간 처리기가 있는 종류는 재생 · 미리보기가 들어가기 · 머물기 · 나가기를 그 처리기로 돈다(`SequenceTimelineUtil::applySpans`) — 새 구간 종류는 처리기 하나와 이 줄 하나다.
         */
        constexpr auto kArrSequenceItemKindInfo = makeKeyedEnumTable<SequenceItemKind, SequenceItemKindInfo>( {
            // 종류, 색, 필수 칸, 허용 칸, 구간 처리기, 대상 켬, 지날 때 알림, 컷, 흔들림, 스폰, 시나리오
            {       SequenceItemKind::Clip,                                                        { SequenceItemKind::Clip, 0xFF80AA80u, kFieldBinding, kFieldBinding, nullptr, true, false, false, false, false, false }},
            {      SequenceItemKind::Event,                                                                  { SequenceItemKind::Event, 0xFF8080AAu, 0u, kFieldBinding, nullptr, false, true, false, false, false, false }},
            {  SequenceItemKind::CameraCut,                                    { SequenceItemKind::CameraCut, 0xFFAA80AAu, kFieldBinding, kFieldBinding | kFieldPreset, nullptr, false, false, true, false, false, false }},
            {SequenceItemKind::CameraShake,                                                 { SequenceItemKind::CameraShake, 0xFF80A0C0u, kFieldBinding, kFieldBinding, nullptr, false, false, false, true, false, false }},
            {      SequenceItemKind::Spawn,                         { SequenceItemKind::Spawn, 0xFF80C0A0u, kFieldBinding | kFieldPrefab, kFieldBinding | kFieldPrefab, nullptr, false, false, false, false, true, false }},
            { SequenceItemKind::Appearance,                    { SequenceItemKind::Appearance, 0xFFC0A070u, kFieldBinding | kFieldPreset, kFieldBinding | kFieldPreset, nullptr, false, true, false, false, false, false }},
            {   SequenceItemKind::Scenario,                                   { SequenceItemKind::Scenario, 0xFF70A0C0u, kFieldScenario, kFieldBinding | kFieldScenario, nullptr, false, true, false, false, false, true }},
            {  SequenceItemKind::Animation, { SequenceItemKind::Animation, 0xFFA0A060u, kFieldBinding | kFieldClip, kFieldBinding | kFieldClip, &kSequenceAnimationSpanHandler, false, false, false, false, false, false }},
            {      SequenceItemKind::Audio,                       { SequenceItemKind::Audio, 0xFF6080C0u, kFieldSound, kFieldBinding | kFieldSound, &kSequenceAudioSpanHandler, false, false, false, false, false, false }},
            {   SequenceItemKind::Subtitle,                   { SequenceItemKind::Subtitle, 0xFFB0B0B0u, kFieldText, kFieldBinding | kFieldText, &kSequenceSubtitleSpanHandler, false, false, false, false, false, false }},
        } ); // SequenceItemKind 를 늘리고 줄을 잊거나 순서를 틀리면 makeKeyedEnumTable 이 컴파일을 멈춘다

        /** @brief 종류 표가 값 순서이고 필수 칸이 허용 칸 안인지 확인합니다. `findItemKindInfo` 가 값으로 바로 찾습니다. */
        constexpr bool isKindTableOrdered()
        {
            for ( const SequenceItemKind kind : EnumRange<SequenceItemKind>{} )
            {
                const SequenceItemKindInfo& info = kArrSequenceItemKindInfo[kind];
                if ( info._kind != kind || ( info._requiredProperties & ~info._allowedProperties ) != 0 )
                    return false;
            }
            return true;
        }

        static_assert( isKindTableOrdered(), "kArrSequenceItemKindInfo must be ordered by SequenceItemKind and its required fields must be allowed" );

        /** @brief 키 트랙 종류 표입니다. 종류마다 한 줄이고 순서는 `SequenceTrackKind` 값 순서입니다(언리얼 Sequencer 의 트랙 에디터 등록 한 줄에 해당). */
        constexpr auto kArrSequenceTrackKindInfo = makeKeyedEnumTable<SequenceTrackKind, SequenceTrackKindInfo>( {
            // 종류, 채널 수, 새 이름 머리, 대상 경로를 쓴다
            { SequenceTrackKind::Transform, { SequenceTrackKind::Transform, kSequenceTransformChannelCount, "Transform", false }},
            {  SequenceTrackKind::Property,                                 { SequenceTrackKind::Property, 1, "Property", true }},
            {   SequenceTrackKind::RigSlot,                                  { SequenceTrackKind::RigSlot, 1, "Rig Slot", true }},
            {SequenceTrackKind::CameraLens,          { SequenceTrackKind::CameraLens, kSequenceLensChannelCount, "Lens", false }},
        } ); // SequenceTrackKind 를 늘리고 줄을 잊거나 순서를 틀리면 makeKeyedEnumTable 이 컴파일을 멈춘다

        /** @brief 트랙 종류 표가 값 순서이고 채널 수가 값 버퍼 안인지 확인합니다. */
        constexpr bool isTrackKindTableOrdered()
        {
            for ( const SequenceTrackKind kind : EnumRange<SequenceTrackKind>{} )
            {
                const SequenceTrackKindInfo& info = kArrSequenceTrackKindInfo[kind];
                if ( info._kind != kind || info._channelCount == 0 || info._channelCount > kSequenceMaxChannelCount )
                    return false;
            }
            return true;
        }

        static_assert( isTrackKindTableOrdered(), "kArrSequenceTrackKindInfo must be ordered by SequenceTrackKind with 1..kSequenceMaxChannelCount channels" );

        /** @brief 프레임 번호가 `kSequenceFrameLimit` 안이면 true 입니다. 밖이면 오류를 남깁니다(@p pWhat 은 칸 이름). */
        bool isFrameWithinLimit( float64 frame, string_view sourceLabel, const utf8* pWhat )
        {
            const float64 limit = static_cast<float64>( kSequenceFrameLimit );
            if ( -limit <= frame && frame <= limit )
                return true;
            SW_LOG_ERROR_ID( "Sequence.FrameOutOfRange", "Sequence '%#': %# %# is outside +-%# frames", sourceLabel, pWhat, frame, kSequenceFrameLimit );
            return false;
        }

        /** @brief 채널 하나의 @p frame 키를 찍습니다(있으면 값만 바꾼다). */
        void setCurveKey( FloatCurve& curve, float32 frame, float32 value )
        {
            for ( FloatCurveKey& key : curve._listKey )
            {
                if ( MathUtil::abs( key._time - frame ) < kSequenceKeyFrameTolerance )
                {
                    key._value = value;
                    curve.sortAndComputeAutoTangents();
                    return;
                }
            }
            (void)curve.addKey( frame, value );
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool SequenceAsset::loadFromAsset( const AssetID& assetID )
    {
        // 빈 id 는 "시퀀스 없음" 이다 — 읽기 오류로 알리지 않는다.
        if ( assetID.view().empty() )
        {
            *this = SequenceAsset{};
            return false;
        }
        return ReflectedXMLFile::loadAsset( assetID, *this ) && finishLoad();
    }

    bool SequenceAsset::loadFromDiskFile( const DiskPath& diskPath )
    {
        if ( diskPath.empty() )
        {
            *this = SequenceAsset{};
            return false;
        }
        return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, *this ) && finishLoad();
    }

    bool SequenceAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( absPath.str().empty() )
            return false;
        return AssetComposer::saveText( absPath, AssetSaveText::makeComplete( toXML() ) ); // 칸을 빼지 않고 쓴다
    }

    bool SequenceAsset::loadFromXMLText( string_view xml )
    {
        return ReflectedXMLFile::loadAssetFromText( xml, "<sequence text>", *this ) && finishLoad();
    }

    bool SequenceAsset::finishLoad()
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

    bool SequenceAsset::validateBindings( string_view sourceLabel ) const
    {
        bool                  bValid = true;
        unordered_set<uint32> setID;
        for ( const SequenceBinding& binding : _listBinding )
        {
            if ( binding._id == kSequenceNoBinding || binding._id >= _nextBindingID )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.BindingIDRange", "Sequence '%#': binding '%#' id %# must be 1 or more and below _nextBindingID %#", sourceLabel, binding._name, binding._id, _nextBindingID );
                bValid = false;
            }
            if ( setID.insert( binding._id ).second == false )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.BindingIDDuplicate", "Sequence '%#': binding id %# appears twice ('%#')", sourceLabel, binding._id, binding._name );
                bValid = false;
            }
        }
        return bValid;
    }

    bool SequenceAsset::validate( string_view sourceLabel ) const
    {
        // 프레임 번호는 `kSequenceFrameLimit` 안이어야 아래의 `+ 1` 과 재생 · 타임라인 쪽의 뺄셈들이 넘치지 않는다.
        bool bValid = isFrameWithinLimit( _frameMin, sourceLabel, "_frameMin" );
        bValid      = isFrameWithinLimit( _frameMax, sourceLabel, "_frameMax" ) && bValid;
        bValid      = isFrameWithinLimit( _cameraPrerollFrames, sourceLabel, "_cameraPrerollFrames" ) && bValid;
        bValid      = validateBindings( sourceLabel ) && bValid;
        if ( _frameMax <= _frameMin )
        {
            SW_LOG_ERROR_ID( "Sequence.FrameOrder", "Sequence '%#': _frameMax %# must be after _frameMin %#", sourceLabel, _frameMax, _frameMin );
            bValid = false;
        }
        for ( const SequenceTrackItem& item : _listItem )
        {
            bValid = isFrameWithinLimit( item._start, sourceLabel, "_start" ) && bValid;
            bValid = isFrameWithinLimit( item._end, sourceLabel, "_end" ) && bValid;
            bValid = isFrameWithinLimit( item._prerollFrames, sourceLabel, "_prerollFrames" ) && bValid;
            if ( item._prerollFrames < SequenceTrackItem::kUseSequencePreroll )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.SequenceItemPrerollFramesMust", "Sequence '%#': item '%#' _prerollFrames %# must be 0 or more (-1: the sequence value)", sourceLabel, item._name, item._prerollFrames );
                bValid = false;
            }
            SequenceItemField            field = SequenceItemField::Count;
            const SequenceItemFieldIssue issue = item.findFieldIssue( &field );
            switch ( issue )
            {
                case SequenceItemFieldIssue::None:
                {
                    break;
                }
                case SequenceItemFieldIssue::UnknownKind:
                {
                    SW_LOG_ERROR_ID( "SequenceAsset.SequenceItemNoItem", "Sequence '%#': item '%#' has no item kind", sourceLabel, item._name );
                    break;
                }
                case SequenceItemFieldIssue::MissingField:
                case SequenceItemFieldIssue::FieldNotAllowed:
                {
                    SW_LOG_ERROR_ID( "SequenceAsset.SequenceItemField", "Sequence '%#': item '%#' - %# is %# for its kind", sourceLabel, item._name, SequenceTrackItem::getFieldPropertyName( field ),
                                     issue == SequenceItemFieldIssue::MissingField ? "required" : "not allowed" );
                    break;
                }
            }
            bValid = issue == SequenceItemFieldIssue::None && bValid;
            if ( item._binding != kSequenceNoBinding && findBinding( item._binding ) == nullptr )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.ItemBindingUnknown", "Sequence '%#': item '%#' refers to binding %# that the sequence does not have", sourceLabel, item._name, item._binding );
                bValid = false;
            }
        }
        // 스폰 바인딩은 시퀀스가 채운다 — 둘이 같은 바인딩을 스폰하면 어느 오브젝트가 그 바인딩인지 정할 수 없다.
        unordered_set<uint32> setSpawned;
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemKindInfo* pInfo = findItemKindInfo( item._kind );
            if ( pInfo == nullptr || pInfo->_bSpawns == false || item._binding == kSequenceNoBinding )
                continue;
            if ( setSpawned.insert( item._binding ).second == false )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.SpawnBindingTwice", "Sequence '%#': two spawn items fill binding %# - each spawned object needs its own binding", sourceLabel, item._binding );
                bValid = false;
            }
        }
        for ( const SequenceKeyTrack& track : _listTrack )
        {
            const uint32 channelCount = SequenceKeyTrack::getChannelCount( track._kind );
            if ( channelCount == 0 || track._listChannel.size() != channelCount )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.SequenceTrackNeedsChannel", "Sequence '%#': track '%#' needs %# channel(s) for its kind, has %#", sourceLabel, track._name, channelCount,
                                 track._listChannel.size() );
                bValid = false;
            }
            if ( findBinding( track._binding ) == nullptr )
            {
                SW_LOG_ERROR_ID( "SequenceAsset.TrackBindingUnknown", "Sequence '%#': track '%#' refers to binding %# that the sequence does not have", sourceLabel, track._name, track._binding );
                bValid = false;
            }
            for ( const FloatCurve& channel : track._listChannel )
            {
                for ( const FloatCurveKey& key : channel._listKey )
                {
                    bValid = isFrameWithinLimit( static_cast<float64>( key._time ), sourceLabel, "key _time" ) && bValid;
                }
            }
        }
        return bValid;
    }

    SequenceItemFieldIssue SequenceTrackItem::findFieldIssue( SequenceItemField* pOutField ) const
    {
        const SequenceItemKindInfo* pKindInfo = SequenceAsset::findItemKindInfo( _kind );
        if ( pKindInfo == nullptr )
            return SequenceItemFieldIssue::UnknownKind;
        // 빈 필수 칸을 두면 재생이 조용히 아무것도 하지 않는다(스폰이 만들지 않고, 시나리오가 부르지 않는다). 남은 다른 종류의 칸은 뜻이 없다.
        for ( uint32 fieldIndex = 0; fieldIndex < static_cast<uint32>( SequenceItemField::Count ); ++fieldIndex )
        {
            const SequenceItemField field   = static_cast<SequenceItemField>( fieldIndex );
            const bool              bFilled = hasField( field );
            SequenceItemFieldIssue  issue   = SequenceItemFieldIssue::None;
            if ( pKindInfo->requiresField( field ) && bFilled == false )
                issue = SequenceItemFieldIssue::MissingField;
            else if ( pKindInfo->allowsField( field ) == false && bFilled )
                issue = SequenceItemFieldIssue::FieldNotAllowed;
            if ( issue == SequenceItemFieldIssue::None )
                continue;
            if ( pOutField != nullptr )
                *pOutField = field;
            return issue;
        }
        return SequenceItemFieldIssue::None;
    }

    float32 SequenceTrackItem::computeEaseWeight( float32 frame ) const
    {
        if ( frame < static_cast<float32>( _start ) || frame > static_cast<float32>( _end ) )
            return 0.0f;
        float32 weight = 1.0f;
        if ( _easeInFrames > 0 )
        {
            BlendCurveDef curveDef{};
            curveDef._curve = _easeInCurve;
            weight *= evaluateBlendWeight( curveDef, ( frame - static_cast<float32>( _start ) ) / static_cast<float32>( _easeInFrames ) );
        }
        if ( _easeOutFrames > 0 )
        {
            BlendCurveDef curveDef{};
            curveDef._curve = _easeOutCurve;
            weight *= evaluateBlendWeight( curveDef, ( static_cast<float32>( _end ) - frame ) / static_cast<float32>( _easeOutFrames ) );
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
        if ( field == SequenceItemField::Scenario )
            return _scenario.path();
        const string* const pText = findStringField( field );
        return pText != nullptr ? *pText : string{};
    }

    bool SequenceTrackItem::setFieldText( SequenceItemField field, string_view text )
    {
        if ( field == SequenceItemField::Prefab )
            return _spawnPrefab.assign( text );
        if ( field == SequenceItemField::Scenario )
            return _scenario.assign( text );
        string* const pText = const_cast<string*>( findStringField( field ) ); // 칸 고르기는 const 쪽 한 곳이다(같은 switch 를 두 벌 두지 않는다)
        if ( pText == nullptr )
            return false;
        *pText = text;
        return true;
    }

    const string* SequenceTrackItem::findStringField( SequenceItemField field ) const
    {
        switch ( field )
        {
            case SequenceItemField::Preset:
                return &_preset;
            case SequenceItemField::Clip:
                return &_clip;
            case SequenceItemField::Sound:
                return &_sound;
            case SequenceItemField::Text:
                return &_text;
            case SequenceItemField::Prefab:
            case SequenceItemField::Scenario:
            case SequenceItemField::Binding:
            case SequenceItemField::Count:
                return nullptr;
        }
        return nullptr;
    }

    const utf8* SequenceTrackItem::getFieldPropertyName( SequenceItemField field )
    {
        switch ( field )
        {
            case SequenceItemField::Binding:
                return "_binding";
            case SequenceItemField::Prefab:
                return "_spawnPrefab";
            case SequenceItemField::Preset:
                return "_preset";
            case SequenceItemField::Scenario:
                return "_scenario";
            case SequenceItemField::Clip:
                return "_clip";
            case SequenceItemField::Sound:
                return "_sound";
            case SequenceItemField::Text:
                return "_text";
            case SequenceItemField::Count:
                return "?";
        }
        return "?";
    }

    string SequenceAsset::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType() );
    }

    const SequenceItemKindInfo* SequenceAsset::findItemKindInfo( SequenceItemKind kind )
    {
        const int32 kindIndex = static_cast<int32>( kind );
        if ( kindIndex < 0 || kindIndex >= static_cast<int32>( SequenceItemKind::Count ) )
            return nullptr;
        return &kArrSequenceItemKindInfo[kind];
    }

    const SequenceTrackKindInfo* SequenceAsset::findTrackKindInfo( SequenceTrackKind kind )
    {
        const int32 kindIndex = static_cast<int32>( kind );
        if ( kindIndex < 0 || kindIndex >= static_cast<int32>( SequenceTrackKind::Count ) )
            return nullptr;
        return &kArrSequenceTrackKindInfo[kind];
    }

    const SequenceBinding* SequenceAsset::findBinding( uint32 bindingID ) const
    {
        if ( bindingID == kSequenceNoBinding )
            return nullptr;
        for ( const SequenceBinding& binding : _listBinding )
        {
            if ( binding._id == bindingID )
                return &binding;
        }
        return nullptr;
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
            const SequenceItemKindInfo* pInfo = findItemKindInfo( item._kind );
            if ( pInfo != nullptr && pInfo->_bSpawns && item._binding == bindingID )
                return &item;
        }
        return nullptr;
    }

    bool SequenceAsset::hasCameraCut() const
    {
        for ( const SequenceTrackItem& item : _listItem )
        {
            const SequenceItemKindInfo* pInfo = findItemKindInfo( item._kind );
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
            const SequenceItemKindInfo* pInfo            = findItemKindInfo( item._kind );
            const bool                  bNotCuttingFrame = pInfo == nullptr || pInfo->_bCutsCamera == false || frame < item._start || item._end < frame;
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
            if ( item._start <= frame && frame <= item._end )
                outListItem.push_back( &item );
        }
    }
} // namespace sw

namespace sw
{
    uint32 SequenceKeyTrack::getChannelCount( SequenceTrackKind kind )
    {
        const SequenceTrackKindInfo* pInfo = SequenceAsset::findTrackKindInfo( kind );
        return pInfo != nullptr ? pInfo->_channelCount : 0;
    }

    const utf8* SequenceKeyTrack::getChannelName( uint32 channelIndex ) const
    {
        if ( channelIndex >= _listChannel.size() )
            return "?";
        if ( _kind == SequenceTrackKind::Transform && channelIndex < kSequenceTransformChannelCount )
            return kArrSequenceTransformChannelName[channelIndex];
        if ( _kind == SequenceTrackKind::CameraLens && channelIndex < kSequenceLensChannelCount )
            return kArrSequenceLensChannelName[channelIndex];
        return _propertyPath.empty() ? "Value" : _propertyPath.c_str();
    }

    void SequenceKeyTrack::fitChannelsToKind()
    {
        const uint32 channelCount = getChannelCount( _kind );
        if ( channelCount != 0 )
            _listChannel.resize( channelCount );
    }

    void SequenceKeyTrack::setKey( float32 frame, const float32* pArrValue, uint32 valueCount )
    {
        if ( pArrValue == nullptr )
            return;
        const uint32 channelCount = static_cast<uint32>( _listChannel.size() );
        for ( uint32 channelIndex = 0; channelIndex < channelCount && channelIndex < valueCount; ++channelIndex )
        {
            setCurveKey( _listChannel[channelIndex], frame, pArrValue[channelIndex] );
        }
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
            { return MathUtil::abs( key._time - frame ) < kSequenceKeyFrameTolerance; } );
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
        if ( MathUtil::abs( fromFrame - toFrame ) < kSequenceKeyFrameTolerance )
            return false;
        bool bMoved = false;
        for ( FloatCurve& channel : _listChannel )
        {
            const auto itFrom = std::find_if( channel._listKey.begin(), channel._listKey.end(), [fromFrame]( const FloatCurveKey& key )
            { return MathUtil::abs( key._time - fromFrame ) < kSequenceKeyFrameTolerance; } );
            if ( itFrom == channel._listKey.end() )
                continue;
            FloatCurveKey moved = *itFrom;
            moved._time         = toFrame;
            channel._listKey.erase( itFrom );
            // 놓은 자리의 키는 옮긴 키가 덮는다.
            (void)VectorUtil::removeIf( channel._listKey, [toFrame]( const FloatCurveKey& key )
            { return MathUtil::abs( key._time - toFrame ) < kSequenceKeyFrameTolerance; } );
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
        const auto itUnique = std::unique( outListFrame.begin(), outListFrame.end(), []( float32 left, float32 right )
        { return MathUtil::abs( left - right ) < kSequenceKeyFrameTolerance; } );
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
            if ( MathUtil::abs( listKey[keyIndex]._time - frame ) < kSequenceKeyFrameTolerance )
                return static_cast<uint32>( keyIndex );
        }
        return nullopt;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct SequenceSpanTracksInternal
        {
            /** @brief 문맥에 프레임 속도가 없을 때 쓰는 값입니다. */
            static constexpr float32 kFallbackFramesPerSecond = 30.0f;

            /** @brief 항목 구간의 길이(초)입니다. 끝 프레임도 구간이라 하나를 더한다. */
            static float32 computeSpanSeconds( const SequenceSpanContext& context )
            {
                const float32 fps = context._framesPerSecond > 0.0f ? context._framesPerSecond : kFallbackFramesPerSecond;
                return static_cast<float32>( context._pItem->_end - context._pItem->_start + 1 ) / fps;
            }

            static SkeletalAnimatorComponent* findAnimator( const SequenceSpanContext& context )
            {
                return context._pTarget != nullptr ? context._pTarget->getComponent<SkeletalAnimatorComponent>() : nullptr;
            }

            static void enterAnimation( const SequenceSpanContext& context )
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
                const string clipPath = pAnimator->makeClipPath( hashed_string( context._pItem->_clip.c_str() ) );
                if ( clipPath.empty() == false )
                    context._pState->_clip = SharedAssetCache<AnimationClip>::acquire( clipPath );
                if ( context._pState->_clip == nullptr )
                    SW_LOG_ERROR_ID( "SequenceSpan.AnimationClipMissing", "Sequence animation '%#' - clip '%#' is not in the bound animation set or could not be read", context._pItem->_name,
                                     context._pItem->_clip );
            }

            static void updateAnimation( const SequenceSpanContext& context )
            {
                SkeletalAnimatorComponent* pAnimator = findAnimator( context );
                if ( pAnimator == nullptr || context._pState->_clip == nullptr )
                    return;
                const float32 fps  = context._framesPerSecond > 0.0f ? context._framesPerSecond : kFallbackFramesPerSecond;
                const float32 time = static_cast<float32>( context._frame - context._pItem->_start ) / fps;
                // 섞임(Ease In · Out)이 세기를 구간 머리 · 꼬리에서 올리고 내린다 — 프레임의 값이라 역재생도 같다.
                const float32 easeWeight = context._pItem->computeEaseWeight( static_cast<float32>( context._frame ) );
                pAnimator->setSequencerOverride( context._pState->_overrideID, context._pState->_clip, time, MathUtil::saturate( context._pItem->_amplitude ) * easeWeight );
            }

            static void leaveAnimation( const SequenceSpanContext& context )
            {
                context._pState->_animatorOverride.reset(); // 이 구간이 연 자리만 — 같은 대상의 다른 구간 · 시퀀스는 그대로 섞는다
                context._pState->_clip.reset();
            }

            /** @brief 시퀀스가 도는 씬이 받은 소리 창구입니다. 없으면(전용 서버 — 오디오를 짓지 않는다 · 하네스) nullptr 입니다. */
            static ISoundPlayer* findSoundPlayer( const SequenceSpanContext& context )
            {
                return context._pManager != nullptr ? findSubsystemFrom<ISoundPlayer>( context._pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
            }

            static void enterAudio( const SequenceSpanContext& context )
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
                    context._pState->_playingID = pSound->postEventOn( *context._pTarget, eventName );
                    return;
                }
                context._pState->_playingID = pSound->postEvent( eventName );
            }

            static void leaveAudio( const SequenceSpanContext& context )
            {
                ISoundPlayer* pSound = findSoundPlayer( context );
                if ( pSound != nullptr )
                    pSound->stop( context._pState->_playingID, -1.0f ); // 음수는 이벤트의 페이드다
                context._pState->_playingID = SoundPlayingID{};
            }

            static void enterSubtitle( const SequenceSpanContext& context )
            {
                ISubtitleSink* pSubtitles = engine::findSubsystem<ISubtitleSink>();
                if ( pSubtitles == nullptr )
                    return;                                                          // 보일 곳이 없는 구성(전용 서버 · 하네스)이다
                const string text = LocalizedMessage( context._pItem->_text ).str(); // 키째 넘긴다 — 보이는 동안 언어를 바꾸면 그 언어로 풀린다
                // 화자는 바인딩의 표시 이름(현지화 키 또는 글)이다 — 씬 오브젝트 이름은 찾기 · 표시에 쓰지 않는다. 바인딩이 없으면 화자 없는 줄이다.
                const SequenceBinding* pBinding = context._pAsset != nullptr ? context._pAsset->findBinding( context._pItem->_binding ) : nullptr;
                const string           speaker  = pBinding != nullptr && pBinding->_name.empty() == false ? LocalizedMessage( pBinding->_name ).str() : string{};
                // 보이는 시간은 벽시계다 — 2 배속이면 구간이 반 시간에 지나간다(속도 0 은 플레이어가 거절한다).
                context._pState->_subtitleLineID = pSubtitles->postSubtitle( speaker, text, computeSpanSeconds( context ) / MathUtil::abs( context._playRate ) );
            }

            static void leaveSubtitle( const SequenceSpanContext& context )
            {
                // 구간 끝까지 보였으면 읽기 시간으로 이미 내려갔을 수 있다 — 없는 줄 번호는 받는 쪽이 무시한다. 멈춤 · 되감기 · 건너뛰기에서 줄이 남지 않게 한다.
                ISubtitleSink* pSubtitles = engine::findSubsystem<ISubtitleSink>();
                if ( pSubtitles != nullptr && context._pState->_subtitleLineID != 0 )
                    pSubtitles->removeSubtitle( context._pState->_subtitleLineID );
                context._pState->_subtitleLineID = 0;
            }
        };
    } // namespace

    const SequenceSpanHandler kSequenceAnimationSpanHandler{ &SequenceSpanTracksInternal::enterAnimation, &SequenceSpanTracksInternal::updateAnimation, &SequenceSpanTracksInternal::leaveAnimation };
    const SequenceSpanHandler kSequenceAudioSpanHandler{ &SequenceSpanTracksInternal::enterAudio, nullptr, &SequenceSpanTracksInternal::leaveAudio };
    const SequenceSpanHandler kSequenceSubtitleSpanHandler{ &SequenceSpanTracksInternal::enterSubtitle, nullptr, &SequenceSpanTracksInternal::leaveSubtitle };
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( SequenceAsset, SequenceAsset::kAssetType );
} // namespace sw
