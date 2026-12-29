#include "pch.h"

#include "Engine/World/Character/Socket/SocketSet.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief `<SocketTypes><Type>` 의 칸입니다. */
    REFLECT()
    struct SocketTypeParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief 소켓 종류 파일 루트(`<SocketTypes>`)입니다. */
    REFLECT()
    struct SocketTypesRootParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Type" )
        vector<SocketTypeParams> _listType{};
    };

    /** @brief 소켓 파일 루트(`<SocketSet>`)입니다. 가상 본과 소켓은 종류마다 되풀이하는 자식 원소다. */
    REFLECT()
    struct SocketSetRootParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "VirtualBone" )
        vector<VirtualBoneDef> _listVirtualBone{};
        PROPERTY( XMLForm = Repeated, Name = "Socket" )
        vector<SocketParams> _listSocket{};
    };

    namespace
    {
        struct SocketSetInternal
        {

            /** @brief 위층 항목에서 적은 필드만 아래층 항목에 옮깁니다. */
            static void mergeSocket( SocketDef& inoutLower, const SocketDef& upper )
            {
                const SocketFieldBit mask = upper._fieldMask;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Parent ) )
                    inoutLower._parent = upper._parent;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Type ) )
                    inoutLower._type = upper._type;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Translation ) )
                    inoutLower._translation = upper._translation;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Rotation ) )
                    inoutLower._rotation = upper._rotation;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Scale ) )
                    inoutLower._scale = upper._scale;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Preview ) )
                    inoutLower._previewMesh = upper._previewMesh;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Fallback ) )
                    inoutLower._listFallback = upper._listFallback;
                if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Anchor ) )
                    inoutLower._anchor = upper._anchor;
                inoutLower._fieldMask |= mask;
            }
        };
    } // namespace

    bool SocketTypeTable::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        // 새 표에 읽어 옮긴다. 같은 파일을 다시 읽어도 앞 종류와 겹쳐 `Character.SocketTypeRepeated` 로 지지 않고, 지면 앞 표 그대로다.
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "SocketTypes", *this, &SocketTypeTable::readRoot );
    }

    bool SocketTypeTable::loadFromAsset( const AssetID& assetID )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "SocketTypes", *this, &SocketTypeTable::readRoot );
    }

    bool SocketTypeTable::loadDefault()
    {
        const string& path = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._defaultSocketTypes.get();
        if ( loadFromAsset( AssetID{ path } ) )
            return true;
        SW_LOG_ERROR_ID( "SocketTypeTable.DefaultSocketTypesCould", "Default socket types '%#' could not be loaded", path.c_str() );
        return false;
    }

    void SocketTypeTable::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        const SocketTypesRootParams params = reader.readProperties<SocketTypesRootParams>( root )._value; // 오류는 읽개의 목록에 쌓인다
        for ( const SocketTypeParams& type : params._listType )
        {
            if ( type._name.empty() )
                continue;
            if ( hasType( type._name ) )
                reader.addError( "Character.SocketTypeRepeated", "<Type> repeats type '%#'", type._name.c_str() );
            else
                _listType.push_back( type._name );
        }
    }

    void SocketTypeTable::addType( const hashed_string& name )
    {
        if ( name.empty() || hasType( name ) )
            return;
        _listType.push_back( name );
    }

    bool SocketTypeTable::hasType( const hashed_string& name ) const
    {
        return VectorUtil::contains( _listType, name );
    }

    float4x4 SocketDef::makeLocalTransform() const
    {
        return float4x4::makeTrs( _translation, _rotation, _scale );
    }

    float4x4 VirtualBoneDef::blend( const float4x4& from, const float4x4& to ) const
    {
        return CharacterGeometryUtil::blendTransforms( from, to, _weight );
    }

    bool SocketSet::loadFromDetachedText( string_view xmlText, string_view sourceName, const SocketTypeTable& types, const CharacterBoneArray* pBones )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "SocketSet", *this, &SocketSet::readLoaded, xmlText, types, pBones );
    }

    void SocketSet::readLoaded( const XMLNode& root, string_view text, const SocketTypeTable& types, const CharacterBoneArray* pBones, CharacterDataReader& reader )
    {
        _baseID = DataInheritance::findBasePath( text ); // 저장이 부모와의 차이로 쓰려고 든다(읽기는 펼친 한 벌이다)
        readRoot( root, types, reader );
        if ( pBones != nullptr )
            (void)validateBones( pBones->_listName, &reader.getIssues() ); // 문제는 읽개의 문맥에 쌓이고 `finish` 가 읽기를 실패로 돌린다
    }

    bool SocketSet::loadFromAsset( const AssetID& assetID, const SocketTypeTable& types, const CharacterBoneArray* pBones )
    {
        // 글을 먼저 읽는다 — 부모(`_base`)는 펼치기 전의 글에만 있다.
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            CharacterDataReader reader( assetID.view() );
            reader.addError( "Character.FileUnreadable", "cannot read" );
            return reader.finish();
        }
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAssetText( text, assetID ), "SocketSet", *this, &SocketSet::readLoaded, string_view{ text }, types, pBones );
    }

    bool SocketSet::saveToFile( const AbsolutePath& absPath, const SocketTypeTable& types ) const
    {
        const string fullText = saveToString();
        string       text     = fullText;
        if ( _baseID.empty() == false )
        {
            SocketSet             parent;
            DataInheritanceSchema schema{ "SocketSet" };
            bool                  bListed = false;
            if ( parent.loadFromAsset( AssetID{ _baseID }, types ) == false )
            {
                DataInheritance::reportBaseNotFound( _baseID, absPath.str() );
                return false;
            }
            const bool bSchemaListed = DataCatalogInheritance::loadRule( DataInheritanceRuleType::Catalog, "SocketSet", schema, bListed ) && bListed;
            if ( bSchemaListed == false || DataCatalogInheritance::tryMakeFileDelta( fullText, parent.saveToString(), schema, _baseID, text ) == false )
            {
                SW_LOG_ERROR_ID( "SocketSet.DeltaNotMade", "Socket set '%#': the difference from base '%#' could not be made (rule <SocketSet> in %#)", absPath.str(), _baseID, DataCatalogInheritance::kTableAssetID );
                return false;
            }
            const expected<void> isBackRead = AssetComposer::validateDeltaReadsBack( text, fullText, _baseID, [&absPath, &types]( const string& deltaText )
            {
                SocketSet reread;
                return reread.loadFromDetachedText( deltaText, absPath.str(), types ) ? reread.saveToString() : string{};
            } );
            if ( isBackRead.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetSave.DeltaNotSaved", "'%#': %# - not saved", absPath.str(), isBackRead.error() );
                return false;
            }
        }
        if ( AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( text, fullText ) ) == false ) // 차이면 펼친 글이 짝이다
        {
            SW_LOG_ERROR_ID( "SocketSet.WriteFailed", "Socket set could not be written: %#", absPath.str() );
            return false;
        }
        return true;
    }

    void SocketSet::readRoot( const XMLNode& root, const SocketTypeTable& types, CharacterDataReader& reader )
    {
        // 칸 · 필수 · 모르는 이름은 스키마가 본다. 여기서는 겹친 이름과 종류만 본다.
        const SocketSetRootParams params = reader.readProperties<SocketSetRootParams>( root )._value;
        for ( const VirtualBoneDef& virtualBone : params._listVirtualBone )
        {
            const bool bIncompleteVirtualBone = virtualBone._name.empty() || virtualBone._from.empty() || virtualBone._to.empty();
            if ( bIncompleteVirtualBone )
                continue;
            if ( findVirtualBone( virtualBone._name ) != nullptr )
                reader.addError( "Character.VirtualBoneRepeated", "<VirtualBone> repeats virtual bone '%#'", virtualBone._name.c_str() );
            else
                _listVirtualBone.push_back( virtualBone );
        }
        for ( const SocketParams& socket : params._listSocket )
        {
            addSocket( socket, types, reader );
        }
    }

    void SocketSet::addSocket( const SocketParams& params, const SocketTypeTable& types, CharacterDataReader& reader )
    {
        SocketDef socket;
        socket._fieldMask = SocketFieldBit::None;
        socket._name      = params._name;
        if ( socket._name.empty() )
            return;
        if ( findSocket( socket._name ) != nullptr )
        {
            reader.addError( "Character.SocketRepeated", "<Socket> repeats socket '%#'", socket._name.c_str() );
            return;
        }
        // 적은 칸만 덮어쓰기 표시를 단다(층이 쌓일 때 적지 않은 칸은 아래 층의 값을 둔다).
        const auto markWritten = [&socket]( bool bWritten, SocketFieldBit bit )
        {
            if ( bWritten )
                socket._fieldMask |= bit;
            return bWritten;
        };
        if ( markWritten( params._parent.has_value(), SocketFieldBit::Parent ) )
            socket._parent = *params._parent;
        if ( markWritten( params._type.has_value(), SocketFieldBit::Type ) )
        {
            socket._type = *params._type;
            if ( socket._type.empty() == false && types.hasType( socket._type ) == false )
                reader.addError( "Character.SocketTypeUnknown", "<Socket name=\"%#\"> has unknown type '%#'", socket._name.c_str(), socket._type.c_str() );
        }
        if ( markWritten( params._translation.has_value(), SocketFieldBit::Translation ) )
            socket._translation = *params._translation;
        if ( markWritten( params._rotation.has_value(), SocketFieldBit::Rotation ) )
            socket._rotation = quaternion::makeFromYawPitchRoll( params._rotation->radians() );
        if ( markWritten( params._scale.has_value(), SocketFieldBit::Scale ) )
            socket._scale = *params._scale;
        if ( markWritten( params._preview.has_value(), SocketFieldBit::Preview ) )
            socket._previewMesh = string( StringUtil::trim( *params._preview ) );
        if ( markWritten( params._listFallback.empty() == false, SocketFieldBit::Fallback ) )
            socket._listFallback = params._listFallback;
        if ( markWritten( params._anchor.has_value(), SocketFieldBit::Anchor ) )
            socket._anchor = *params._anchor;
        _listSocket.push_back( std::move( socket ) );
    }

    string SocketSet::saveToString() const
    {
        XMLDocument document;
        XMLNode     root = document.appendRoot( "SocketSet" );
        for ( const VirtualBoneDef& virtualBone : _listVirtualBone )
        {
            XMLNode node = root.appendChild( "VirtualBone" );
            XMLFields::writeFieldText( node, virtualBone, virtualBone._name, virtualBone._name.view() );
            XMLFields::writeFieldText( node, virtualBone, virtualBone._from, virtualBone._from.view() );
            XMLFields::writeFieldText( node, virtualBone, virtualBone._to, virtualBone._to.view() );
            XMLFields::writeFieldText( node, virtualBone, virtualBone._weight, CharacterDataReader::formatFloat( virtualBone._weight ) );
        }
        const SocketParams shape{};
        for ( const SocketDef& socket : _listSocket )
        {
            XMLNode node = root.appendChild( "Socket" );
            XMLFields::writeFieldText( node, shape, shape._name, socket._name.view() );
            const SocketFieldBit mask = socket._fieldMask;
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Parent ) && socket._parent.empty() == false )
                XMLFields::writeFieldText( node, shape, shape._parent, socket._parent.view() );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Type ) && socket._type.empty() == false )
                XMLFields::writeFieldText( node, shape, shape._type, socket._type.view() );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Translation ) )
                XMLFields::writeFieldText( node, shape, shape._translation, CharacterDataReader::formatFloat3( socket._translation ) );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Rotation ) )
                XMLFields::writeFieldText( node, shape, shape._rotation, CharacterDataReader::formatRotation( socket._rotation ) );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Scale ) )
                XMLFields::writeFieldText( node, shape, shape._scale, CharacterDataReader::formatFloat3( socket._scale ) );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Preview ) && socket._previewMesh.empty() == false )
                XMLFields::writeFieldText( node, shape, shape._preview, socket._previewMesh );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Fallback ) && socket._listFallback.empty() == false )
                XMLFields::writeFieldText( node, shape, shape._listFallback, CharacterDataReader::formatNameList( socket._listFallback ) );
            if ( EnumUtil::hasAnyFlag( mask, SocketFieldBit::Anchor ) )
                XMLFields::writeFieldText( node, shape, shape._anchor, EnumNameCache::getEnumName( socket._anchor ) );
        }
        return document.saveToString();
    }

    void SocketSet::addSocket( const SocketDef& socket )
    {
        VectorUtil::upsertBy<&SocketDef::_name>( _listSocket, socket );
    }

    void SocketSet::addVirtualBone( const VirtualBoneDef& virtualBone )
    {
        VectorUtil::upsertBy<&VirtualBoneDef::_name>( _listVirtualBone, virtualBone );
    }

    const SocketDef* SocketSet::findSocket( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&SocketDef::_name>( _listSocket, name );
    }

    const VirtualBoneDef* SocketSet::findVirtualBone( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&VirtualBoneDef::_name>( _listVirtualBone, name );
    }

    void SocketSet::clear()
    {
        _listSocket.clear();
        _listVirtualBone.clear();
        _baseID.clear();
    }

    void SocketSet::applyOverride( const SocketSet& upper )
    {
        for ( const VirtualBoneDef& virtualBone : upper._listVirtualBone )
        {
            addVirtualBone( virtualBone );
        }
        for ( const SocketDef& upperSocket : upper._listSocket )
        {
            SocketDef* pLowerSocket = VectorUtil::findBy<&SocketDef::_name>( _listSocket, upperSocket._name );
            if ( pLowerSocket != nullptr )
                SocketSetInternal::mergeSocket( *pLowerSocket, upperSocket );
            else
                _listSocket.push_back( upperSocket );
        }
    }

    bool SocketSet::validateReferences( const SocketTypeTable& types, ValidationContext* pOutIssues ) const
    {
        bool bValid = true;
        for ( const SocketDef& socket : _listSocket )
        {
            if ( socket._type.empty() == false && types.hasType( socket._type ) == false )
            {
                bValid = false;
                if ( pOutIssues != nullptr )
                    pOutIssues->addError( "Character.SocketTypeUnknown", "socket '%#' has unknown type '%#'", socket._name.c_str(), socket._type.c_str() );
            }
            for ( const hashed_string& fallback : socket._listFallback )
            {
                if ( findSocket( fallback ) != nullptr )
                    continue;
                bValid = false;
                if ( pOutIssues != nullptr )
                    pOutIssues->addError( "Character.SocketFallbackUnknown", "socket '%#' has unknown fallback '%#'", socket._name.c_str(), fallback.c_str() );
            }
        }
        return bValid;
    }

    bool SocketSet::validateBones( const vector<hashed_string>& listBoneName, ValidationContext* pOutIssues ) const
    {
        bool bValid = true;
        for ( const VirtualBoneDef& virtualBone : _listVirtualBone )
        {
            const bool bFromKnown = VectorUtil::contains( listBoneName, virtualBone._from );
            const bool bToKnown   = VectorUtil::contains( listBoneName, virtualBone._to );
            if ( bFromKnown && bToKnown )
                continue;
            bValid = false;
            if ( pOutIssues != nullptr )
                pOutIssues->addError( "Character.VirtualBoneBoneUnknown", "virtual bone '%#' names a bone the skeleton does not have ('%#')", virtualBone._name.c_str(), bFromKnown ? virtualBone._to.c_str() : virtualBone._from.c_str() );
        }
        for ( const SocketDef& socket : _listSocket )
        {
            const bool bParentEmptyOrResolved = socket._parent.empty() || VectorUtil::contains( listBoneName, socket._parent ) || findVirtualBone( socket._parent ) != nullptr;
            if ( bParentEmptyOrResolved )
                continue;
            bValid = false;
            if ( pOutIssues != nullptr )
                pOutIssues->addError( "Character.SocketParentBoneUnknown", "socket '%#' has unknown parent bone '%#'", socket._name.c_str(), socket._parent.c_str() );
        }
        return bValid;
    }

    bool SocketSet::tryComputeSocketTransform( const SocketDef& socket, const CharacterBoneArray& bones, float4x4& outUnitTransform ) const
    {
        float4x4 parentTransform;
        if ( tryComputeParentTransform( socket, bones, parentTransform ) == false )
            return false;
        outUnitTransform = socket.makeLocalTransform() * parentTransform;
        return true;
    }

    bool SocketSet::tryComputeParentTransform( const SocketDef& socket, const CharacterBoneArray& bones, float4x4& outUnitTransform ) const
    {
        const optional<float4x4> parent = findParentTransform( socket, [&bones]( const hashed_string& name )
        { return bones.findModelTransform( name ); } );
        if ( parent.has_value() == false )
            return false;
        outUnitTransform = *parent;
        return true;
    }

    /** @brief 소켓 종류 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( SocketTypes, AssetTypeDesc::makeDataFile( "sockettypes", AssetPathRule{ {}, {}, ".sockettypes.xml" }, AssetTypeLoader::of<SocketTypeTable>() ) );
} // namespace sw

#include "SocketSet.cpp.gen.inl"
