#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/PairedAnimationEditModel.h"

#include "Core/Base/Duration.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Compose/AssetComposer.h"

namespace sw::editor
{
    namespace
    {
        struct PairedAnimationEditModelInternal
        {
            /** @brief 값이 유한하고 0 이상이 아니면 오류입니다(대상은 칸 이름). */
            static expected<void> validateNonNegative( float32 value, const utf8* pField )
            {
                if ( MathUtil::isFinite( value ) && value >= 0.0f )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "Value must be finite and 0 or more", pField } );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    PairedAnimationEditModel::PairedAnimationEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _content{}
        , _state{ stack, PairedAnimationDef::makeXMLText( PairedAnimationContentDef{}, AssetFieldWrite::OmitDefaults ) }
        , _scrubTime{ 0.0f }
        , _selectedNotify{ kNoNotify }
    {
        _state.bindMeasured( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return _content; } ),
                             SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const PairedAnimationContentDef& snapshot )
        {
            _content = snapshot;
            return true;
        } ),
                             SW_DELEGATE_LAMBDA( MeasureDelegate, []( const PairedAnimationContentDef& snapshot )
        { return static_cast<uint64>( PairedAnimationDef::makeXMLText( snapshot, AssetFieldWrite::WriteAll ).size() ); } ),
                             std::move( readInteraction ) );
    }

    template <typename TMutate>
    void PairedAnimationEditModel::commitEdit( string_view label, TMutate&& mutate )
    {
        (void)_state.getEditRecorder().edit( label, [&mutate]()
        {
            mutate();
            return true;
        } );
    }

    ToolAssetLoadResult PairedAnimationEditModel::readDocument( string_view path, PairedAnimationContentDef& outStaged, string& outStatus ) const
    {
        StringBuilder<constant::buffer::kMax512> status;
        const optional<DiskPath>                 diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( path );
        if ( diskPath.has_value() == false )
        {
            status.appendFormat( "The paired animation '%#' has no file on disk to read", path );
            outStatus = string( status.view() );
            return ToolAssetLoadResult::Malformed;
        }
        string             text;
        PairedAnimationDef loaded;
        if ( FileUtil::readTextFile( *diskPath, text ).has_value() == false || loaded.loadFromDetachedText( text, diskPath->str() ) == false )
        {
            SW_LOG_WARNING_ID( "PairedAnimationEditModel.PairedAnimationFileCould", "Paired animation file could not be read: %#", string( diskPath->str() ).c_str() );
            status.appendFormat( "The paired animation '%#' could not be read - see the log", diskPath->str() );
            outStatus = string( status.view() );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged = loaded.getContent();
        outStatus = "Loaded";
        return ToolAssetLoadResult::Loaded;
    }

    void PairedAnimationEditModel::applyDocument( string_view /*path*/, PairedAnimationContentDef&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _content = std::move( staged );
        _state.reset( saveToString() );
        _scrubTime      = 0.0f;
        _selectedNotify = kNoNotify;
    }

    expected<void> PairedAnimationEditModel::saveDocument( AssetWriter& writer, const DiskPath& path )
    {
        if ( isValid() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The paired animation breaks a rule (see the log) - fix it before saving" } );
        const string           text         = saveToString();
        const string           completeText = PairedAnimationDef::makeXMLText( _content, AssetFieldWrite::WriteAll );
        const AssetWriteResult saved        = writer.save( path, [&text, &completeText]( const AbsolutePath& writable )
               { return AssetComposer::saveText( writable, AssetSaveText::makeWithComplete( text, completeText ) ); } );
        // 거절은 문이 경고로 알렸다 — 상태 줄이 쓰기 실패와 다른 까닭을 보이게 글을 나눈다(파일을 바꾼 것은 바깥, 버전 관리 · 다른 편집기다)
        if ( saved == AssetWriteResult::Refused )
            return unexpected( Error{ ErrorKind::ExternalFailure, "Not saved - the file is read-only or changed on disk", path.str() } );
        if ( saved == AssetWriteResult::Failed )
            return unexpected( Error{ ErrorKind::ExternalFailure, "The file could not be written", path.str() } );
        _state.markSaved( text );
        return {};
    }

    bool PairedAnimationEditModel::isValid() const
    {
        PairedAnimationDef check;
        return check.loadFromDetachedText( saveToString(), "paired animation editor" );
    }

    expected<void> PairedAnimationEditModel::setDuration( float32 seconds )
    {
        expected<void> check = PairedAnimationEditModelInternal::validateNonNegative( seconds, "Duration" );
        if ( check.has_value() == false )
            return check;
        if ( seconds <= 0.0f )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Duration must be positive" } );
        commitEdit( "Set Duration", [this, seconds]()
        {
            _content._duration = Duration::fromSeconds( seconds ); // 슬라이더가 주는 float 초를 여기서 한 번 바꾼다
            setScrubTime( _scrubTime );                            // 줄었으면 스크럽 시각도 자른다
        } );
        return {};
    }

    expected<void> PairedAnimationEditModel::setRoleStart( uint32 roleIndex, float32 seconds )
    {
        expected<void> check = validateRoleIndex( roleIndex ).and_then( [seconds]()
        { return PairedAnimationEditModelInternal::validateNonNegative( seconds, "Start" ); } );
        if ( check.has_value() == false )
            return check;
        if ( _content._listRole[roleIndex]._bAnchor )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The anchor role starts at 0", _content._listRole[roleIndex]._name.view() } );
        commitEdit( "Set Role Start", [this, roleIndex, seconds]()
        { _content._listRole[roleIndex]._startSeconds = seconds; } );
        return {};
    }

    expected<void> PairedAnimationEditModel::setRoleBlend( uint32 roleIndex, Duration enterSeconds, Duration exitSeconds )
    {
        const expected<void> check = validateRoleIndex( roleIndex )
                                         .and_then( [enterSeconds]()
        { return PairedAnimationEditModelInternal::validateNonNegative( enterSeconds.toSecondsFloat32(), "Enter blend" ); } )
                                         .and_then( [exitSeconds]()
        { return PairedAnimationEditModelInternal::validateNonNegative( exitSeconds.toSecondsFloat32(), "Exit blend" ); } );
        if ( check.has_value() == false )
            return check;
        commitEdit( "Set Role Blend", [this, roleIndex, enterSeconds, exitSeconds]()
        {
            _content._listRole[roleIndex]._enterBlendSeconds = enterSeconds;
            _content._listRole[roleIndex]._exitBlendSeconds  = exitSeconds;
        } );
        return {};
    }

    expected<void> PairedAnimationEditModel::setRoleOffset( uint32 roleIndex, const float3& offset, const Radians yaw )
    {
        expected<void> check = validateRoleIndex( roleIndex );
        if ( check.has_value() == false )
            return check;
        PairedAnimationRoleDef& role     = _content._listRole[roleIndex];
        const bool              bAligned = role._bAnchor == false && role._align != PairedAnimationAlign::None;
        if ( bAligned == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Role does not align (align is none or it is the anchor)", role._name.view() } );
        const bool bFinite = offset.isFinite() && MathUtil::isFinite( yaw.radians() );
        if ( bFinite == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Offset and yaw must be finite" } );
        commitEdit( "Set Role Offset", [&role, &offset, yaw]()
        {
            role._offset = offset;
            role._yaw    = Radians::fromRadians( MathUtil::wrapAngle( yaw.radians() ) );
        } );
        return {};
    }

    expected<void> PairedAnimationEditModel::setRoleOffsetFromWorld( uint32 roleIndex, const float3& anchorPosition, float32 anchorYaw, const float3& rolePosition, float32 roleYaw )
    {
        // `PairedAnimationDef::computeAlignTarget` 의 역 — 앵커 요를 되돌려 앵커 기준 자리로 만든다.
        const quaternion unrotate = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, -anchorYaw );
        const float3     offset   = float3::transform( rolePosition - anchorPosition, unrotate );
        const Radians    yaw      = Radians::fromRadians( roleYaw - anchorYaw );
        return setRoleOffset( roleIndex, offset, yaw );
    }

    expected<void> PairedAnimationEditModel::setRoleWarpEnd( uint32 roleIndex, float32 seconds )
    {
        expected<void> check = validateRoleIndex( roleIndex ).and_then( [seconds]()
        { return PairedAnimationEditModelInternal::validateNonNegative( seconds, "Warp end" ); } );
        if ( check.has_value() == false )
            return check;
        PairedAnimationRoleDef& role = _content._listRole[roleIndex];
        if ( role._bAnchor || role._align != PairedAnimationAlign::Warp )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Role does not warp", role._name.view() } );
        commitEdit( "Set Role Warp End", [&role, seconds]()
        { role._warpEndSeconds = seconds; } );
        return {};
    }

    expected<void> PairedAnimationEditModel::addNotify( const hashed_string& name, const hashed_string& role, float32 time )
    {
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Notify name is empty" } );
        const bool bTimeInRange = MathUtil::isFinite( time ) && 0.0f <= time && time <= _content._duration.toSecondsFloat32();
        if ( bTimeInRange == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Notify time must be within the timeline" } );
        bool bRoleKnown = false;
        for ( const PairedAnimationRoleDef& roleDef : _content._listRole )
        {
            bRoleKnown = bRoleKnown || roleDef._name == role;
        }
        if ( bRoleKnown == false )
            return unexpected( Error{ ErrorKind::NotFound, "Role is not in this paired animation", role.view() } );
        commitEdit( "Add Notify", [this, &name, &role, time]()
        { _content._listNotify.push_back( PairedAnimationNotifyDef{ name, role, time } ); } );
        return {};
    }

    expected<void> PairedAnimationEditModel::removeNotify( uint32 notifyIndex )
    {
        expected<void> check = validateNotifyIndex( notifyIndex );
        if ( check.has_value() == false )
            return check;
        commitEdit( "Remove Notify", [this, notifyIndex]()
        { _content._listNotify.erase( _content._listNotify.begin() + static_cast<ptrdiff_t>( notifyIndex ) ); } );
        _selectedNotify = kNoNotify; // 뒤 알림의 번호가 당겨진다
        return {};
    }

    void PairedAnimationEditModel::selectNotify( int32 notifyIndex )
    {
        _selectedNotify = notifyIndex >= 0 && static_cast<size_t>( notifyIndex ) < _content._listNotify.size() ? notifyIndex : kNoNotify;
    }

    int32 PairedAnimationEditModel::getSelectedNotify() const
    {
        return _selectedNotify >= 0 && static_cast<size_t>( _selectedNotify ) < _content._listNotify.size() ? _selectedNotify : kNoNotify;
    }

    expected<void> PairedAnimationEditModel::setNotifyTime( uint32 notifyIndex, float32 time )
    {
        expected<void> check = validateNotifyIndex( notifyIndex );
        if ( check.has_value() == false )
            return check;
        const bool bTimeInRange = MathUtil::isFinite( time ) && 0.0f <= time && time <= _content._duration.toSecondsFloat32();
        if ( bTimeInRange == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Notify time must be within the timeline" } );
        commitEdit( "Set Notify Time", [this, notifyIndex, time]()
        { _content._listNotify[notifyIndex]._time = time; } );
        return {};
    }

    expected<void> PairedAnimationEditModel::setNotifyRole( uint32 notifyIndex, const hashed_string& role )
    {
        expected<void> check = validateNotifyIndex( notifyIndex );
        if ( check.has_value() == false )
            return check;
        bool bRoleKnown = false;
        for ( const PairedAnimationRoleDef& roleDef : _content._listRole )
        {
            bRoleKnown = bRoleKnown || roleDef._name == role;
        }
        if ( bRoleKnown == false )
            return unexpected( Error{ ErrorKind::NotFound, "Role is not in this paired animation", role.view() } );
        commitEdit( "Set Notify Role", [this, notifyIndex, &role]()
        { _content._listNotify[notifyIndex]._role = role; } );
        return {};
    }

    void PairedAnimationEditModel::setScrubTime( float32 seconds )
    {
        const float32 upper = _content._duration > Duration::zero() ? _content._duration.toSecondsFloat32() : 0.0f;
        _scrubTime          = MathUtil::isFinite( seconds ) ? MathUtil::clamp( seconds, 0.0f, upper ) : 0.0f;
    }

    PairedAnimationRolePreview PairedAnimationEditModel::computeRolePreview( uint32 roleIndex, Duration clipLength ) const
    {
        const float32              clipLengthSeconds = clipLength.toSecondsFloat32(); // 스크럽 시각이 float 초다
        PairedAnimationRolePreview preview{};
        if ( roleIndex >= _content._listRole.size() )
            return preview;
        const PairedAnimationRoleDef& role = _content._listRole[roleIndex];
        if ( role._bAnchor )
        {
            preview._stage    = PairedAnimationRoleStage::Playing;
            preview._clipTime = clipLengthSeconds > 0.0f ? MathUtil::min( _scrubTime, clipLengthSeconds ) : _scrubTime;
            return preview;
        }
        if ( _scrubTime < role._startSeconds )
            return preview; // Waiting
        const float32 clipTime  = _scrubTime - role._startSeconds;
        const bool    bFinished = clipLengthSeconds > 0.0f && clipTime > clipLengthSeconds;
        preview._stage          = bFinished ? PairedAnimationRoleStage::Exited : PairedAnimationRoleStage::Playing;
        preview._clipTime       = bFinished ? clipLengthSeconds : clipTime;
        return preview;
    }

    void PairedAnimationEditModel::collectNotifiesBetween( float32 fromSeconds, float32 toSeconds, vector<uint32>& outListNotifyIndex ) const
    {
        for ( uint32 notifyIndex = 0; notifyIndex < static_cast<uint32>( _content._listNotify.size() ); ++notifyIndex )
        {
            const float32 time     = _content._listNotify[notifyIndex]._time;
            const bool    bCrossed = fromSeconds < time && time <= toSeconds;
            if ( bCrossed )
                outListNotifyIndex.push_back( notifyIndex );
        }
    }

    void PairedAnimationEditModel::computeRoleTarget( uint32 roleIndex, const float3& anchorPosition, float32 anchorYaw, float3& outPosition, float32& outYaw ) const
    {
        outPosition = anchorPosition;
        outYaw      = anchorYaw;
        if ( roleIndex >= _content._listRole.size() )
            return;
        const PairedAnimationRoleDef& role     = _content._listRole[roleIndex];
        const bool                    bAligned = role._bAnchor == false && role._align != PairedAnimationAlign::None;
        if ( bAligned )
            PairedAnimationDef::computeAlignTarget( anchorPosition, anchorYaw, role, outPosition, outYaw );
    }

    expected<void> PairedAnimationEditModel::validateRoleIndex( uint32 roleIndex ) const
    {
        if ( roleIndex < _content._listRole.size() )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "Role index is out of range" } );
    }

    expected<void> PairedAnimationEditModel::validateNotifyIndex( uint32 notifyIndex ) const
    {
        if ( notifyIndex < _content._listNotify.size() )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "Notify index is out of range" } );
    }
} // namespace sw::editor
