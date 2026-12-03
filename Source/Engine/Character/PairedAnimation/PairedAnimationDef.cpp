#include "pch.h"

#include "Engine/Character/PairedAnimation/PairedAnimationDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StagedRead.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct PairedAnimationDefInternal
        {
            static constexpr const utf8* kRootName                = "PairedAnimation";
            static constexpr const utf8* kArrAlignOnlyAttribute[] = { "offset", "yaw", "maxAlignDistance" };

            /** @brief 각이 [-180, 180] 도 밖이거나 유한하지 않으면 오류를 남깁니다. 경계는 데이터 글 `180` 이 읽히는 것과 같은 라디안이다. */
            static void requireHalfTurn( CharacterDataReader& reader, const XMLNode& node, const utf8* pName, const Radians angle )
            {
                requireFinite( reader, node, pName, angle.radians() );
                const Radians halfTurn = Radians::fromDegrees( 180.0f );
                const bool    bInRange = -halfTurn <= angle && angle <= halfTurn;
                if ( bInRange == false )
                {
                    utf8 arrMessage[constant::buffer::kMax256];
                    formatstring( arrMessage, constant::buffer::kMax256, "attribute '%#' must be within -180 and 180 degrees", pName );
                    reader.addError( "Character.PairedHalfTurnRange", node, arrMessage );
                }
            }

            /** @brief 유한하지 않으면(`nan` · `inf`) 오류를 남깁니다. */
            static void requireFinite( CharacterDataReader& reader, const XMLNode& node, const utf8* pName, float32 value )
            {
                if ( MathUtil::isFinite( value ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "attribute '%#' is not finite", pName );
                    reader.addError( "Character.PairedNotFinite", node, message );
                }
            }

            /** @brief 유한하지 않거나 음수면 오류를 남깁니다. */
            static void requireNonNegative( CharacterDataReader& reader, const XMLNode& node, const utf8* pName, float32 value )
            {
                requireFinite( reader, node, pName, value );
                if ( value < 0.0f )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "attribute '%#' is negative", pName );
                    reader.addError( "Character.PairedNegative", node, message );
                }
            }

            /** @brief 음수 길이면 오류를 남깁니다. */
            static void requireNonNegative( CharacterDataReader& reader, const XMLNode& node, const utf8* pName, Duration value )
            {
                if ( value < Duration::zero() )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "attribute '%#' is negative", pName );
                    reader.addError( "Character.PairedNegative", node, message );
                }
            }

            /**
             * @brief `align` 글(열거자 이름 `None` · `Snap` · `Warp`)을 풉니다. 없거나 모르는 값이면 오류를 남기고 `None` 입니다(읽기는 `finish` 에서 실패한다).
             * @details 글 그대로 푼다 — 이름으로 읽으면 `None` 이 빈 이름과 같아 "적지 않음"과 가를 수 없다.
             */
            static PairedAnimationAlign parseAlign( CharacterDataReader& reader, const XMLNode& node )
            {
                const utf8* pText = node.findAttribute( "align" );
                if ( pText == nullptr )
                {
                    reader.addError( "Character.PairedAlignMissing", node, "needs attribute 'align'" );
                    return PairedAnimationAlign::None;
                }
                // 칸 이름 · 모르는 속성은 스키마가 보았다. 여기서는 값의 철자만 푼다
                if ( const optional<PairedAnimationAlign> align = tryParseEnum<PairedAnimationAlign>( pText ) )
                    return *align;
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "attribute 'align' must be None, Snap or Warp: '%#'", pText );
                reader.addError( "Character.PairedAlignInvalid", node, message );
                return PairedAnimationAlign::None;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PairedAnimationDef::PairedAnimationDef()
        : _content{}
        , _sourcePath{}
        , _anchorRoleIndex{ constant::invalid_index::kUint32 }
    {
    }

    void PairedAnimationDef::clear()
    {
        _content = PairedAnimationContentDef{};
        _sourcePath.clear();
        _anchorRoleIndex = constant::invalid_index::kUint32;
    }

    string PairedAnimationDef::makeXMLText( const PairedAnimationContentDef& content, AssetFieldWrite fieldWrite )
    {
        const bool  bWriteAll = fieldWrite == AssetFieldWrite::WriteAll;
        XMLDocument document;
        XMLNode     root = document.appendRoot( PairedAnimationDefInternal::kRootName );
        root.appendAttribute( "durationSeconds", CharacterDataReader::formatFloat( content._duration.toSecondsFloat32() ).c_str() );
        for ( const PairedAnimationRoleDef& role : content._listRole )
        {
            XMLNode node = root.appendChild( "Role" );
            node.appendAttribute( "name", role._name.view() );
            if ( role._bAnchor || bWriteAll )
                node.appendAttribute( "anchor", role._bAnchor ? "true" : "false" );
            node.appendAttribute( "required", role._bRequired ? "true" : "false" );
            node.appendAttribute( "clip", role._clip.view() );
            if ( role._startSeconds != 0.0f || bWriteAll )
                node.appendAttribute( "start", CharacterDataReader::formatFloat( role._startSeconds ).c_str() );
            if ( role._skeletonPath.empty() == false || bWriteAll )
                node.appendAttribute( "skeleton", string_view{ role._skeletonPath.toText() } );
            if ( role._bAnchor == false )
                node.appendAttribute( "align", getEnumName( role._align ) );
            const bool bAligned = role._bAnchor == false && role._align != PairedAnimationAlign::None;
            if ( bAligned )
            {
                node.appendAttribute( "offset", CharacterDataReader::formatFloat3( role._offset ).c_str() );
                if ( role._yaw != Radians{} || bWriteAll )
                    node.appendAttribute( "yaw", CharacterDataReader::formatFloat( role._yaw.degrees() ).c_str() );
                node.appendAttribute( "maxAlignDistance", CharacterDataReader::formatFloat( role._maxAlignDistance ).c_str() );
            }
            if ( role._bAnchor == false && role._align == PairedAnimationAlign::Warp )
                node.appendAttribute( "warpEnd", CharacterDataReader::formatFloat( role._warpEndSeconds ).c_str() );
            node.appendAttribute( "enterBlendSeconds", CharacterDataReader::formatFloat( role._enterBlendSeconds.toSecondsFloat32() ).c_str() );
            node.appendAttribute( "exitState", role._exitState.view() );
            node.appendAttribute( "exitBlendSeconds", CharacterDataReader::formatFloat( role._exitBlendSeconds.toSecondsFloat32() ).c_str() );
        }
        for ( const PairedAnimationNotifyDef& notify : content._listNotify )
        {
            XMLNode node = root.appendChild( "Notify" );
            node.appendAttribute( "name", notify._name.view() );
            node.appendAttribute( "time", CharacterDataReader::formatFloat( notify._time ).c_str() );
            node.appendAttribute( "role", notify._role.view() );
        }
        if ( content._bHasSelect )
        {
            XMLNode node = root.appendChild( "Select" );
            node.appendAttribute( "role", content._select._role.view() );
            node.appendAttribute( "minAngle", CharacterDataReader::formatFloat( content._select._minBearing.degrees() ).c_str() );
            node.appendAttribute( "maxAngle", CharacterDataReader::formatFloat( content._select._maxBearing.degrees() ).c_str() );
            node.appendAttribute( "maxDistance", CharacterDataReader::formatFloat( content._select._maxDistance ).c_str() );
        }
        return document.saveToString();
    }

    bool PairedAnimationDef::matchesSelect( const float4x4& anchorWorld, const float3& rolePosition ) const
    {
        if ( _content._bHasSelect == false )
            return true;
        const float3  forward   = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, anchorWorld );
        const float32 anchorYaw = MathUtil::atan2( forward._x, forward._z );
        float3        offset    = rolePosition - anchorWorld.getTranslation();
        offset._y               = 0.0f;
        if ( offset.getLength() > _content._select._maxDistance )
            return false;
        const Radians bearing = Radians::fromRadians( MathUtil::wrapAngle( MathUtil::atan2( offset._x, offset._z ) - anchorYaw ) );
        // 최소가 최대보다 크면 ±180° 를 지나는 구간(뒤쪽)이다.
        const PairedAnimationSelectDef& select = _content._select;
        if ( select._minBearing <= select._maxBearing )
            return select._minBearing <= bearing && bearing <= select._maxBearing;
        return bearing >= select._minBearing || bearing <= select._maxBearing;
    }

    void PairedAnimationDef::computeAlignTarget( const float3& anchorPosition, float32 anchorYaw, const PairedAnimationRoleDef& role, float3& outPosition, float32& outYaw )
    {
        const quaternion turn = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, anchorYaw );
        outPosition           = anchorPosition + float3::transform( role._offset, turn );
        outYaw                = MathUtil::wrapAngle( anchorYaw + role._yaw.radians() );
    }

    bool PairedAnimationDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        CharacterDataReader reader( sourceName );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.parseRoot( document, xmlText, PairedAnimationDefInternal::kRootName, root );
        return StagedRead::into( *this, [&]( PairedAnimationDef& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            return reader.finish();
        } );
    }

    bool PairedAnimationDef::loadFromAsset( const AssetID& assetID )
    {
        const string_view   path = assetID.view();
        CharacterDataReader reader( path );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.loadRoot( document, assetID, PairedAnimationDefInternal::kRootName, root );
        return StagedRead::into( *this, [&]( PairedAnimationDef& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            if ( reader.finish() == false )
                return false;
            staged._sourcePath = string{ path };
            return true;
        } );
    }

    optional<uint32> PairedAnimationDef::findRoleIndex( const hashed_string& roleName ) const
    {
        return VectorUtil::findIndexBy<&PairedAnimationRoleDef::_name, uint32>( _content._listRole, roleName );
    }

    void PairedAnimationDef::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        PairedAnimationRootParams rootParams = reader.readProperties<PairedAnimationRootParams>( root )._value; // 오류는 읽개의 목록에 쌓이고 `finish` 가 읽기를 실패로 돌린다
        _content._duration                   = rootParams._durationSeconds;
        if ( rootParams._durationSeconds <= Duration::zero() )
            reader.addError( "Character.PairedDurationInvalid", root, "attribute 'durationSeconds' must be positive" );
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            if ( child.isNamed( "Role" ) )
                readRole( child, reader );
            else if ( child.isNamed( "Notify" ) )
                readNotify( child, reader );
            else if ( child.isNamed( "Select" ) )
                readSelect( child, reader );
            else
                reader.reportUnknownElement( child );
        }
        validate( reader );
    }

    void PairedAnimationDef::readRole( const XMLNode& node, CharacterDataReader& reader )
    {
        PairedAnimationRoleParams params = reader.readProperties<PairedAnimationRoleParams>( node )._value;
        PairedAnimationRoleDef    role;
        role._name              = params._name;
        role._clip              = params._clip;
        role._exitState         = params._exitState;
        role._skeletonPath      = params._skeleton;
        role._bRequired         = params._bRequired;
        role._bAnchor           = params._bAnchor;
        role._startSeconds      = params._start;
        role._enterBlendSeconds = params._enterBlendSeconds;
        role._exitBlendSeconds  = params._exitBlendSeconds;
        PairedAnimationDefInternal::requireNonNegative( reader, node, "start", role._startSeconds );
        PairedAnimationDefInternal::requireNonNegative( reader, node, "enterBlendSeconds", role._enterBlendSeconds );
        PairedAnimationDefInternal::requireNonNegative( reader, node, "exitBlendSeconds", role._exitBlendSeconds );

        // 앵커는 기준이라 정렬을 적지 않는다. 앵커 밖의 역할은 정렬 방식을 꼭 적는다(적지 않음 = 맞추지 않음으로 두지 않는다).
        const bool bHasAlign = node.hasAttribute( "align" );
        if ( role._bAnchor && bHasAlign )
            reader.addError( "Character.PairedAnchorHasAlign", node, "is the anchor and must not have 'align'" );
        else if ( role._bAnchor == false )
            role._align = PairedAnimationDefInternal::parseAlign( reader, node );

        const bool bAligned = role._align == PairedAnimationAlign::Snap || role._align == PairedAnimationAlign::Warp;
        if ( bAligned )
        {
            // 정렬하는 역할에만 필수다 — 스키마는 정렬과 상관없이 선택 칸으로 두고 여기서 적었는지 본다.
            for ( const utf8* pName : { "offset", "maxAlignDistance" } )
            {
                if ( node.hasAttribute( pName ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "needs attribute '%#'", pName );
                    reader.addError( "Character.AttributeMissing", node, message );
                }
            }
            role._offset           = params._offset;
            role._yaw              = params._yaw;
            role._maxAlignDistance = params._maxAlignDistance;
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                PairedAnimationDefInternal::requireFinite( reader, node, "offset", role._offset.data()[axis] );
            }
            PairedAnimationDefInternal::requireFinite( reader, node, "yaw", role._yaw.radians() );
            PairedAnimationDefInternal::requireNonNegative( reader, node, "maxAlignDistance", role._maxAlignDistance );
        }
        else
        {
            for ( const utf8* pName : PairedAnimationDefInternal::kArrAlignOnlyAttribute )
            {
                if ( node.hasAttribute( pName ) )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "has '%#' but does not align (align is snap or warp)", pName );
                    reader.addError( "Character.PairedAlignOnlyAttribute", node, message );
                }
            }
        }
        if ( role._align == PairedAnimationAlign::Warp )
        {
            if ( node.hasAttribute( "warpEnd" ) == false )
                reader.addError( "Character.AttributeMissing", node, "needs attribute 'warpEnd'" );
            role._warpEndSeconds = params._warpEnd;
            PairedAnimationDefInternal::requireFinite( reader, node, "warpEnd", role._warpEndSeconds );
            // 크로스페이드가 끝나야 루트 모션 프레임의 클립이 이 역할의 클립이 된다 — 그 전에 창이 끝나면 한 번도 휘지 않는다.
            if ( role._warpEndSeconds <= role._enterBlendSeconds.toSecondsFloat32() ) // warpEnd 는 클립 타임라인 시각(float)이다
                reader.addError( "Character.PairedWarpEndOrder", node, "attribute 'warpEnd' must be after 'enterBlendSeconds'" );
        }
        else if ( node.hasAttribute( "warpEnd" ) )
        {
            reader.addError( "Character.PairedWarpEndNotWarp", node, "has 'warpEnd' but align is not warp" );
        }
        if ( role._name.empty() == false && findRoleIndex( role._name ).has_value() )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message.data(), message.capacity(), "repeats role '%#'", role._name.c_str() );
            reader.addError( "Character.PairedRoleRepeated", node, message );
            return;
        }
        _content._listRole.push_back( std::move( role ) );
    }

    void PairedAnimationDef::readNotify( const XMLNode& node, CharacterDataReader& reader )
    {
        PairedAnimationNotifyParams params = reader.readProperties<PairedAnimationNotifyParams>( node )._value;
        PairedAnimationNotifyDef    notify;
        notify._name = params._name;
        notify._role = params._role;
        notify._time = params._time;
        PairedAnimationDefInternal::requireNonNegative( reader, node, "time", notify._time );
        _content._listNotify.push_back( notify );
    }

    void PairedAnimationDef::readSelect( const XMLNode& node, CharacterDataReader& reader )
    {
        PairedAnimationSelectParams params = reader.readProperties<PairedAnimationSelectParams>( node )._value;
        if ( _content._bHasSelect )
        {
            reader.addError( "Character.PairedSelectRepeated", node, "repeats <Select> (a paired animation has at most one)" );
            return;
        }
        _content._bHasSelect          = true;
        _content._select._role        = params._role;
        _content._select._maxDistance = params._maxDistance;
        _content._select._minBearing  = params._minAngle;
        _content._select._maxBearing  = params._maxAngle;
        PairedAnimationDefInternal::requireHalfTurn( reader, node, "minAngle", params._minAngle );
        PairedAnimationDefInternal::requireHalfTurn( reader, node, "maxAngle", params._maxAngle );
        PairedAnimationDefInternal::requireNonNegative( reader, node, "maxDistance", _content._select._maxDistance );
    }

    void PairedAnimationDef::validate( CharacterDataReader& reader )
    {
        // 앵커는 정확히 하나 — 세션 시계가 앵커 플레이어의 시각이다.
        uint32 anchorCount = 0;
        for ( size_t roleIndex = 0; roleIndex < _content._listRole.size(); ++roleIndex )
        {
            const PairedAnimationRoleDef& role = _content._listRole[roleIndex];
            if ( role._bAnchor == false )
                continue;
            ++anchorCount;
            _anchorRoleIndex = static_cast<uint32>( roleIndex );
            if ( role._bRequired == false )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "anchor role '%#' must be required", role._name.c_str() );
                reader.addError( "Character.PairedAnchorNotRequired", message );
            }
            if ( role._startSeconds != 0.0f )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "anchor role '%#' must start at 0", role._name.c_str() );
                reader.addError( "Character.PairedAnchorStart", message );
            }
        }
        if ( anchorCount != 1 )
            reader.addError( "Character.PairedAnchorCount", anchorCount == 0 ? "has no anchor role (exactly one role needs anchor=\"true\")" : "has more than one anchor role" );

        for ( const PairedAnimationRoleDef& role : _content._listRole )
        {
            if ( role._startSeconds >= _content._duration.toSecondsFloat32() ) // 타임라인 위 시각이 float 초다
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "role '%#' starts at or after the end of the timeline", role._name.c_str() );
                reader.addError( "Character.PairedRoleAfterEnd", message );
            }
        }
        for ( const PairedAnimationNotifyDef& notify : _content._listNotify )
        {
            if ( notify._time > _content._duration.toSecondsFloat32() )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "notify '%#' is after the end of the timeline", notify._name.c_str() );
                reader.addError( "Character.PairedNotifyAfterEnd", message );
            }
            if ( notify._role.empty() == false && findRoleIndex( notify._role ).has_value() == false )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "notify '%#' names unknown role '%#'", notify._name.c_str(), notify._role.c_str() );
                reader.addError( "Character.PairedNotifyRoleUnknown", message );
            }
        }
        // 고르기 조건은 앵커 밖의 역할을 앵커에서 본다.
        if ( _content._bHasSelect && _content._select._role.empty() == false )
        {
            const optional<uint32> selectRoleIndex = findRoleIndex( _content._select._role );
            utf8                   arrMessage[constant::buffer::kMax256];
            arrMessage[0] = '\0';
            if ( selectRoleIndex.has_value() == false )
                formatstring( arrMessage, constant::buffer::kMax256, "<Select> names unknown role '%#'", _content._select._role.c_str() );
            else if ( _content._listRole[*selectRoleIndex]._bAnchor )
                formatstring( arrMessage, constant::buffer::kMax256, "<Select> role '%#' is the anchor (select measures another role from the anchor)", _content._select._role.c_str() );
            if ( arrMessage[0] != '\0' )
                reader.addError( "Character.PairedSelectRoleInvalid", arrMessage );
        }
        // 세션이 시각 순서로 한 커서를 지나며 낸다.
        VectorUtil::sort<SortStability::Stable>( _content._listNotify, []( const PairedAnimationNotifyDef& lhs, const PairedAnimationNotifyDef& rhs )
        { return lhs._time < rhs._time; } );
    }
} // namespace sw
