#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/SocketEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    namespace
    {
        struct SocketEditModelInternal
        {
            static hashed_string makeName( const string& text ) { return hashed_string( string_view( text ) ); }

            /** @brief 이름의 반대편이 있으면 그것을, 없으면 같은 이름을 반환합니다. */
            static hashed_string mirrorNameOrSame( const MirrorNameRules& rules, const hashed_string& name )
            {
                string mirrored;
                if ( name.empty() == false && rules.tryGetMirrorName( name.view(), mirrored ) )
                    return makeName( mirrored );
                return name;
            }
        };
    } // namespace

    SocketEditModel::SocketEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _sockets{}
        , _types{}
        , _mirrorRules{}
        , _listBoneName{}
        , _state{ stack, _sockets.saveToString() }
        , _mirrorAxis{ CoordinateAxis::X }
        , _revision{ 0 }
        , _issueRevision{ 0 }
        , _listIssue{}
        , _bIssueFresh{ SW_FALSE }
    {
        _state.bindMeasured( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return _sockets; } ),
                             SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const SocketSet& snapshot )
        {
            _sockets = snapshot;
            ++_revision;
            return true;
        } ),
                             SW_DELEGATE_LAMBDA( MeasureDelegate, []( const SocketSet& snapshot )
        { return static_cast<uint64>( snapshot.saveToString().size() ); } ),
                             std::move( readInteraction ) );
    }

    bool SocketEditModel::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        SocketSet loaded;
        if ( loaded.loadFromDetachedText( xmlText, sourceName, _types ) == false )
            return false;
        applyLoaded( std::move( loaded ) );
        return true;
    }

    bool SocketEditModel::readFile( const DiskPath& absolutePath, SocketSet& outSockets ) const
    {
        string text;
        if ( FileUtil::readTextFile( absolutePath, text ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "SocketEditModel.SocketFileCouldNot", "Socket file could not be read: %#", string( absolutePath.str() ).c_str() );
            return false;
        }
        return outSockets.loadFromDetachedText( text, absolutePath.str(), _types );
    }

    void SocketEditModel::applyLoaded( SocketSet&& sockets )
    {
        _sockets = std::move( sockets );
        ++_revision;
        _state.reset( _sockets.saveToString() );
    }

    void SocketEditModel::clear()
    {
        _sockets.clear();
        ++_revision;
        _state.reset( _sockets.saveToString() );
    }

    bool SocketEditModel::saveDocument( AssetWriter& writer, const DiskPath& path )
    {
        // 부모(`_base`)를 가리키던 파일은 부모와의 차이로 쓴다 — 실패 이유는 `SocketSet::saveToFile` 이 알린다.
        const bool bSaved = writer.save( path, [this]( const AbsolutePath& writable )
        { return _sockets.saveToFile( writable, _types ); } ) == AssetWriteResult::Written;
        if ( bSaved == false )
            return false;
        _state.markSaved( _sockets.saveToString() ); // 저장한 글은 펼친 한 벌이다(저장한 상태로 되돌리기가 읽는다)
        return true;
    }

    bool SocketEditModel::isUnsaved() const
    {
        return _state.isUnsaved();
    }

    const vector<string>& SocketEditModel::pollIssues()
    {
        if ( _bIssueFresh != SW_FALSE && _issueRevision == _revision )
            return _listIssue;
        // 검사는 엔진의 두 함수가 정한다(`SocketSet::validateReferences` · `validateBones`) — 게임이 읽을 때와 같은 규칙이다. 종류 표 · 스켈레톤을 아직 못 받았으면 그 검사는 하지 않는다.
        ValidationContext issues;
        if ( _types.getTypes().empty() == false )
            (void)_sockets.validateReferences( _types, &issues );
        if ( _listBoneName.empty() == false )
            (void)_sockets.validateBones( _listBoneName, &issues );
        _listIssue.clear();
        for ( const ValidationIssue& issue : issues.getIssues() )
        {
            _listIssue.push_back( issue._message );
        }
        _issueRevision = _revision;
        _bIssueFresh   = SW_TRUE;
        return _listIssue;
    }

    expected<void> SocketEditModel::addSocket( const hashed_string& name, const hashed_string& parent, const hashed_string& type )
    {
        if ( name.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "Socket name is empty" } );
        if ( _sockets.findSocket( name ) != nullptr )
            return unexpected( Error{ ErrorType::AlreadyExists, "Socket already exists", name.view() } );
        if ( isParentAllowed( parent ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Parent is not a bone of this skeleton", parent.view() } );
        if ( isTypeAllowed( type ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Type is not in the type table", type.view() } );

        SocketDef socket;
        socket._name      = name;
        socket._parent    = parent;
        socket._type      = type;
        socket._fieldMask = SocketFieldBit::All;
        commitSocket( "Add Socket", socket );
        return {};
    }

    expected<void> SocketEditModel::removeSocket( const hashed_string& name )
    {
        if ( _sockets.findSocket( name ) == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "Socket does not exist", name.view() } );
        vector<SocketDef> listKept;
        for ( const SocketDef& socket : _sockets.getSockets() )
        {
            if ( ( socket._name == name ) == false )
                listKept.push_back( socket );
        }
        commitSockets( "Remove Socket", listKept );
        return {};
    }

    expected<void> SocketEditModel::renameSocket( const hashed_string& oldName, const hashed_string& newName )
    {
        if ( _sockets.findSocket( oldName ) == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "Socket does not exist", oldName.view() } );
        if ( newName.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "Socket name is empty" } );
        // 대소문자만 바꾸는 이름 바꾸기는 해시가 같아 자기 자신으로 겹쳐 보이므로 자기 자신은 제외한다.
        const bool bSameSocket = oldName == newName;
        if ( bSameSocket == false && _sockets.findSocket( newName ) != nullptr )
            return unexpected( Error{ ErrorType::AlreadyExists, "Socket already exists", newName.view() } );

        vector<SocketDef> listRenamed = _sockets.getSockets();
        for ( SocketDef& socket : listRenamed )
        {
            if ( socket._name == oldName )
                socket._name = newName;
            for ( hashed_string& fallback : socket._listFallback )
            {
                if ( fallback == oldName )
                    fallback = newName;
            }
        }
        commitSockets( "Rename Socket", listRenamed );
        return {};
    }

    template <typename TMutate>
    expected<void> SocketEditModel::editField( const hashed_string& name, string_view label, SocketFieldBit fieldBit, TMutate&& mutate )
    {
        expected<SocketDef> edit = copySocket( name );
        if ( edit.has_value() == false )
            return unexpected( edit.error() );
        mutate( *edit );
        commitField( label, *edit, fieldBit );
        return {};
    }

    expected<void> SocketEditModel::setParent( const hashed_string& name, const hashed_string& parent )
    {
        if ( isParentAllowed( parent ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Parent is not a bone of this skeleton", parent.view() } );
        return editField( name, "Set Socket Parent", SocketFieldBit::Parent, [&]( SocketDef& socket )
        { socket._parent = parent; } );
    }

    expected<void> SocketEditModel::setType( const hashed_string& name, const hashed_string& type )
    {
        if ( isTypeAllowed( type ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Type is not in the type table", type.view() } );
        return editField( name, "Set Socket Type", SocketFieldBit::Type, [&]( SocketDef& socket )
        { socket._type = type; } );
    }

    expected<void> SocketEditModel::setTranslation( const hashed_string& name, const float3& translation )
    {
        return editField( name, "Move Socket", SocketFieldBit::Translation, [&]( SocketDef& socket )
        { socket._translation = translation; } );
    }

    expected<void> SocketEditModel::setRotationDegrees( const hashed_string& name, const float3& degrees )
    {
        return editField( name, "Rotate Socket", SocketFieldBit::Rotation, [&]( SocketDef& socket )
        { socket._rotation = quaternion::makeFromYawPitchRoll( degrees * MathUtil::kDegreeToRadian ); } );
    }

    expected<void> SocketEditModel::setScale( const hashed_string& name, const float3& scale )
    {
        return editField( name, "Scale Socket", SocketFieldBit::Scale, [&]( SocketDef& socket )
        { socket._scale = scale; } );
    }

    expected<void> SocketEditModel::setUnitTransform( const hashed_string& name, const float4x4& unitTransform, const float4x4& parentUnitTransform )
    {
        // 소켓의 유닛 변환은 로컬 × 부모(행벡터)다 — 로컬 = 유닛 × 부모⁻¹.
        float3     translation;
        quaternion rotation;
        float3     scale;
        if ( ( unitTransform * parentUnitTransform.inverse() ).decomposeLossy( scale, rotation, translation ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "Socket got a transform with no scale to take apart", name.view() } );
        const SocketDef* pSocket = _sockets.findSocket( name );
        if ( pSocket == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "Socket does not exist", name.view() } );
        const float3         scaleDelta    = scale - pSocket->_scale;
        const bool           bScaleChanged = MathUtil::abs( scaleDelta._x ) > MathUtil::kLooseEpsilon || MathUtil::abs( scaleDelta._y ) > MathUtil::kLooseEpsilon ||
                                             MathUtil::abs( scaleDelta._z ) > MathUtil::kLooseEpsilon;
        const SocketFieldBit fieldBits     = SocketFieldBit::Translation | SocketFieldBit::Rotation | ( bScaleChanged ? SocketFieldBit::Scale : SocketFieldBit::None );
        SocketDef            socket        = *pSocket;
        socket._translation                = translation;
        socket._rotation                   = rotation;
        if ( bScaleChanged )
            socket._scale = scale;
        commitField( "Move Socket", socket, fieldBits );
        return {};
    }

    expected<void> SocketEditModel::setPreviewMesh( const hashed_string& name, string_view previewMesh )
    {
        return editField( name, "Set Socket Preview", SocketFieldBit::Preview, [&]( SocketDef& socket )
        { socket._previewMesh = string( previewMesh ); } );
    }

    expected<void> SocketEditModel::setAnchor( const hashed_string& name, SocketAnchor anchor )
    {
        return editField( name, "Set Socket Anchor", SocketFieldBit::Anchor, [&]( SocketDef& socket )
        { socket._anchor = anchor; } );
    }

    expected<void> SocketEditModel::setFallback( const hashed_string& name, const vector<hashed_string>& listFallback )
    {
        for ( const hashed_string& fallback : listFallback )
        {
            if ( fallback == name )
                return unexpected( Error{ ErrorType::InvalidArgument, "A socket cannot be its own fallback", name.view() } );
        }
        return editField( name, "Set Socket Fallback", SocketFieldBit::Fallback, [&]( SocketDef& socket )
        { socket._listFallback = listFallback; } );
    }

    expected<hashed_string> SocketEditModel::mirrorSocket( const hashed_string& name )
    {
        const expected<SocketDef> copied = copySocket( name );
        if ( copied.has_value() == false )
            return unexpected( copied.error() );
        const SocketDef& source = *copied;

        string mirrorText;
        if ( _mirrorRules.tryGetMirrorName( name.view(), mirrorText ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "Socket has no left or right token in its name", name.view() } );

        SocketDef mirrored = source;
        mirrored._name     = SocketEditModelInternal::makeName( mirrorText );
        mirrored._parent   = SocketEditModelInternal::mirrorNameOrSame( _mirrorRules, source._parent );
        if ( isParentAllowed( mirrored._parent ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Mirrored parent is not a bone of this skeleton", mirrored._parent.view() } );
        mirrored._translation = MirrorPoseUtil::mirrorTranslation( source._translation, _mirrorAxis );
        mirrored._rotation    = MirrorPoseUtil::mirrorRotation( source._rotation, _mirrorAxis );
        for ( hashed_string& fallback : mirrored._listFallback )
        {
            fallback = SocketEditModelInternal::mirrorNameOrSame( _mirrorRules, fallback );
        }

        commitSocket( "Mirror Socket", mirrored );
        return mirrored._name;
    }

    void SocketEditModel::commitSocket( string_view label, const SocketDef& socket )
    {
        (void)_state.getEditRecorder().edit( label, [this, &socket]
        {
            _sockets.addSocket( socket );
            ++_revision;
            return true;
        } );
    }

    void SocketEditModel::commitSockets( string_view label, const vector<SocketDef>& listSocket )
    {
        (void)_state.getEditRecorder().edit( label, [this, &listSocket]
        {
            replaceSockets( listSocket );
            ++_revision;
            return true;
        } );
    }

    void SocketEditModel::commitField( string_view label, SocketDef socket, SocketFieldBit fieldBit )
    {
        socket._fieldMask |= fieldBit;
        commitSocket( label, socket );
    }

    expected<SocketDef> SocketEditModel::copySocket( const hashed_string& name ) const
    {
        const SocketDef* pSocket = _sockets.findSocket( name );
        if ( pSocket == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "Socket does not exist", name.view() } );
        return *pSocket;
    }

    void SocketEditModel::replaceSockets( const vector<SocketDef>& listSocket )
    {
        const vector<VirtualBoneDef> listVirtualBone = _sockets.getVirtualBones();
        _sockets.clear();
        for ( const VirtualBoneDef& virtualBone : listVirtualBone )
        {
            _sockets.addVirtualBone( virtualBone );
        }
        for ( const SocketDef& socket : listSocket )
        {
            _sockets.addSocket( socket );
        }
    }

    bool SocketEditModel::isParentAllowed( const hashed_string& parent ) const
    {
        // 비어 있으면 메시 루트이고, 본 목록이 없으면 검증하지 않는다. 가상 본도 부모가 될 수 있다.
        if ( parent.empty() || _listBoneName.empty() )
            return true;
        return VectorUtil::contains( _listBoneName, parent ) || _sockets.findVirtualBone( parent ) != nullptr;
    }

    bool SocketEditModel::isTypeAllowed( const hashed_string& type ) const
    {
        if ( type.empty() || _types.getTypes().empty() )
            return true;
        return _types.hasType( type );
    }
} // namespace sw::editor
