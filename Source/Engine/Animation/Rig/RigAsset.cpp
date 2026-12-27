#include "pch.h"

#include "Engine/Animation/Rig/RigAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Rig/RigIKNodes.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementRow.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct RigAssetInternal
        {
            /** @brief 엔진 노드 종류를 모두 등록합니다(`RigNodeRegistrySubsystem` 의 생성자가 부른다). 한 묶음이 거절돼도 나머지 묶음을 등록하고, 거절이 있었으면 false 입니다. */
            [[nodiscard]] static bool registerEngineNodes( RigNodeRegistrySubsystem& registry )
            {
                static constexpr bool ( *kArrRegister[] )( RigNodeRegistrySubsystem& ) = { &RigIKNodes::registerNodes, &RigConstraintNodes::registerNodes,
                                                                                           &RigSecondaryNodes::registerNodes, &RigJiggleNode::registerNodes };
                bool bAllRegistered                                                    = true;
                for ( bool ( *pRegister )( RigNodeRegistrySubsystem& ) : kArrRegister )
                {
                    if ( pRegister( registry ) == false )
                        bAllRegistered = false;
                }
                return bAllRegistered;
            }

            /**
             * @brief 상속 규칙입니다. 대상과 노드는 이름이 열쇠이고, 순서가 결과를 바꾸는 노드는 `_before` · `_after` 로 끼운다(언리얼 Control Rig 자식 · 유니티 없음 — 기억에 의존).
             * @details 노드 안의 목록(`bones` · `limits` · `feet`)은 열쇠가 없어 통째로 바뀐다 — 사슬은 순서 자체가 뜻이다. 노드 종류를 바꾸려면 칸이 달라지므로 `_op="Replace"` 다(남은 칸은 읽기의 모르는 칸 오류).
             */
            static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ "RigAsset" };
                schema._listField.push_back( DataInheritanceSchema::makeKeyedList( "targets", "name" ) );
                schema._listField.push_back( DataInheritanceSchema::makeKeyedList( "nodes", "name" ) );
                return schema;
            }
        };
        SW_DATA_INHERITANCE_SCHEMA( RigAsset, &RigAssetInternal::makeInheritanceSchema ); // 팩 쿠커가 루트 이름으로 찾는다
    } // namespace

    RigNodeRegistrySubsystem::RigNodeRegistrySubsystem()
        : _registry{ kSubsystemName, RegistrationOrder::Insertion, TextCase::IgnoreCase }
        , _bEngineNodesRegistered{ RigAssetInternal::registerEngineNodes( *this ) ? SW_TRUE : SW_FALSE } // 앞에 선언한 `_registry` 가 선 뒤에 등록한다
    {
    }

    SW_ENGINE_SUBSYSTEM_SLOT( RigNodeRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( RigNodeRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );

    bool RigNodeRegistrySubsystem::registerNodes( span<const RigNodeType> listType )
    {
        bool bAllAdded = true;
        for ( const RigNodeType& type : listType )
        {
            if ( _registry.addOwnedLogged( make_unique<RigNodeType>( type ), "Rig node type", type._name ) != RegistrationResult::Added )
                bAllAdded = false;
        }
        return bAllAdded;
    }

    unique_ptr<RigNode> RigNodeRegistrySubsystem::createNode( const hashed_string& typeName ) const
    {
        const optional<uint32> found = _registry.findIndexByName( typeName.view() ); // 목록이 대소문자를 무시한다
        if ( found.has_value() == false )
            return nullptr;
        const RigNodeFactory pFactory = _registry.getAt( *found )->_factory;
        unique_ptr<RigNode>  node     = pFactory != nullptr ? pFactory() : nullptr;
        if ( node != nullptr )
            node->_typeName = hashed_string( string_view{ _registry.getNameAt( *found ) } ); // 데이터의 철자가 아니라 등록 이름이다 — 이름 찾기는 대소문자를 무시해 "jiggle" 로 적은 노드가 종류 비교(`kTypeName`)에서 빠졌다
        return node;
    }

    const RigNodeType* RigNodeRegistrySubsystem::findType( const hashed_string& typeName ) const
    {
        return _registry.findByName( typeName.view() );
    }

    vector<hashed_string> RigNodeRegistrySubsystem::getTypeNames() const
    {
        vector<hashed_string> listName;
        _registry.collectNames( listName );
        return listName;
    }

    RigAsset::RigAsset()
        : _listTarget{}
        , _listNode{}
        , _contentID{}
        , _bPlanar{ SW_FALSE }
    {
    }

    RigAsset::~RigAsset() = default;

    RigAsset::RigAsset( RigAsset&& ) noexcept            = default;
    RigAsset& RigAsset::operator=( RigAsset&& ) noexcept = default;

    void RigAsset::clear()
    {
        _listTarget.clear();
        _listNode.clear();
        _contentID.reset();
        _bPlanar = SW_FALSE;
    }

    optional<uint32> RigAsset::findTargetIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&RigTargetDef::_name, uint32>( _listTarget, name );
    }

    bool RigAsset::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        return loadComposed( xml, sourceLabel, AssetComposeContext::forSchema( &RigAssetInternal::makeInheritanceSchema ) );
    }

    bool RigAsset::loadComposed( string_view xml, string_view sourceLabel, const AssetComposeContext& context )
    {
        return StagedRead::into( *this, [&]( RigAsset& staged )
        {
            string flatText;
            bool   bComposed = false; // 펼치지 않으면 flatText 는 빈 채로 남는다
            if ( AssetComposer::compose( xml, sourceLabel, context, flatText, bComposed ) == false )
                return false;
            XMLDocument document;
            XMLNode     root;
            if ( XMLReadUtil::parseRoot( document, flatText.empty() ? xml : string_view{ flatText }, sourceLabel, "RigAsset", root ) != XMLRootStatus::Found )
            {
                SW_LOG_ERROR_ID( "RigAsset.RigMalformedXMLExpected", "Rig '%#': malformed XML (expected a <RigAsset> root)", sourceLabel );
                return false;
            }
            ValidationContext issues( sourceLabel );
            const bool        bParsed = staged.parseRoot( root, issues );
            (void)issues.report();
            if ( bParsed )
                staged._contentID = IdentityToken::make(); // 번호 발급기 대신 정체성 토큰 — 쓰는 쪽(`PoseModifierComponent`)이 들고 비교한다
            return bParsed;
        } );
    }

    bool RigAsset::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "RigAsset.RigCouldNotRead", "Rig '%#' could not be read", path );
            return false;
        }
        return loadComposed( text, path, AssetComposeContext::forSchema( &RigAssetInternal::makeInheritanceSchema ).withAsset( assetID ) );
    }

    bool RigAsset::parseRoot( const XMLNode& root, ValidationContext& issues )
    {
        using Element                          = XMLElementRow<RigAsset>;
        static constexpr Element kArrElement[] = {
            Element::of<&RigAsset::loadTargets>( RigAssetRootParams::kTargetsElement ).once(),
            Element::of<&RigAsset::loadNodes>( RigAssetRootParams::kNodesElement ).required(),
        };
        const auto [rootParams, bRootRead] = XMLFields::readProperties<RigAssetRootParams>( root, issues );
        _bPlanar                           = rootParams._bPlanar ? SW_TRUE : SW_FALSE;
        return bRootRead && XMLElementReadResult::readChildren( *this, root, issues, kArrElement, XMLSourceText{} ).isClean();
    }

    bool RigAsset::loadTargets( const XMLNode& list, ValidationContext& issues )
    {
        const auto [params, bRead] = XMLFields::readProperties<RigTargetListParams>( list, issues );
        bool bAdded                = bRead;
        for ( const RigTargetParams& target : params._listTarget )
        {
            bAdded = bAdded && addTarget( target, issues );
        }
        return bAdded;
    }

    bool RigAsset::loadNodes( const XMLNode& list, ValidationContext& issues )
    {
        using Element                          = XMLElementRow<RigAsset>;
        static constexpr Element kArrElement[] = {
            Element::of<&RigAsset::loadNode>( kXMLItemTag ),
        };
        const bool bClean = XMLElementReadResult::readChildren( *this, list, issues, kArrElement, XMLSourceText{} ).isClean();
        if ( bClean && _listNode.empty() )
        {
            issues.addError( "RigAsset.RigNodesMustNot", "'nodes' must not be empty" );
            return false;
        }
        return bClean;
    }

    bool RigAsset::addTarget( const RigTargetParams& params, ValidationContext& issues )
    {
        RigTargetDef target         = static_cast<const RigTargetDef&>( params ); // 바탕 칸만 옮긴다 — 읽기 전용 칸은 아래에서 푼다
        target._offset._translation = params._translation;
        target._offset._rotation    = quaternion::makeFromYawPitchRoll( params._rotation.radians() );

        const bool   bTrace      = params._traceFrom.empty() == false;
        const uint32 sourceCount = ( target._bone.empty() ? 0u : 1u ) + ( target._socket.empty() ? 0u : 1u ) + ( target._object.empty() ? 0u : 1u ) + ( bTrace ? 1u : 0u ) +
                                   ( target._bHostPoint ? 1u : 0u );
        if ( sourceCount != 1 )
        {
            issues.addError( "RigAsset.RigTargetMustName", "target '%#' must name exactly one of 'bone', 'socket', 'object', 'trace_from', 'point'", target._name.c_str() );
            return false;
        }
        const bool bPointWithFrame = target._bHostPoint && ( target._skeletalMesh.empty() == false || target._space.empty() == false );
        if ( bPointWithFrame )
        {
            issues.addError( "RigAsset.RigPointTargetInvalid", "target '%#' is a host point and cannot name 'skeletalMesh' or 'space'", target._name.c_str() );
            return false;
        }
        // 접촉 대상은 자기 유닛 본에서 쏜다 — 광선 길이 · 방향은 필수다(기본값으로 조용히 0 길이 광선이 되지 않게).
        const bool bTracePropertiesWithoutTrace = bTrace == false && ( params._traceDistance > 0.0f || params._traceDirection.getLengthSquared() > 0.0f );
        const bool bTraceInvalid                = bTrace && ( params._traceDistance <= 0.0f || params._traceDirection.getLengthSquared() < MathUtil::kEpsilon || target._skeletalMesh.empty() == false ||
                                                              target._space.empty() == false );
        if ( bTracePropertiesWithoutTrace || bTraceInvalid )
        {
            issues.addError( "RigAsset.RigTraceTargetInvalid",
                             "target '%#' - a trace target needs 'trace_from', 'trace_direction' (non-zero) and 'trace_distance' (> 0) and cannot name 'skeletalMesh' or 'space'",
                             target._name.c_str() );
            return false;
        }
        if ( bTrace )
        {
            target._bone                 = params._traceFrom;
            target._trace._direction     = params._traceDirection.normalized();
            target._trace._distance      = params._traceDistance;
            target._trace._surfaceOffset = params._surfaceOffset;
            target._trace._blendSpeed    = params._blendSpeed;
        }
        if ( target._object.empty() == false && target._skeletalMesh.empty() == false )
        {
            issues.addError( "RigAsset.RigTargetObjectCannot", "target '%#' is an object and cannot name a 'skeletalMesh'", target._name.c_str() );
            return false;
        }
        if ( target._bHostPoint )
            target._trace._blendSpeed = params._blendSpeed;
        if ( bTrace )
            target._kind = RigTargetKind::Trace;
        else if ( target._bHostPoint )
            target._kind = RigTargetKind::Point;
        else if ( target._bone.empty() == false )
            target._kind = RigTargetKind::Bone;
        else
            target._kind = target._socket.empty() == false ? RigTargetKind::Socket : RigTargetKind::Object;
        if ( findTargetIndex( target._name ).has_value() )
        {
            issues.addError( "RigAsset.RigDuplicateTargetName", "duplicate target name '%#'", target._name.c_str() );
            return false;
        }
        _listTarget.push_back( target );
        return true;
    }

    bool RigAsset::loadNode( const XMLNode& value, ValidationContext& issues )
    {
        // 종류만 먼저 읽는다 — 다른 칸은 그 종류의 노드가 읽으며 모르는 이름을 가린다.
        const auto [typeParams, bTypeRead] = XMLFields::readProperties<RigNodeTypeParams>( value, issues, []( const utf8* )
        { return true; } );
        if ( bTypeRead == false )
            return false;
        const hashed_string& typeName = typeParams._type;
        unique_ptr<RigNode>  node     = engine::getSubsystem<RigNodeRegistrySubsystem>().createNode( typeName );
        if ( node == nullptr )
        {
            issues.addError( "RigAsset.RigUnknownNodeType", "unknown node type '%#'", typeName.c_str() );
            return false;
        }
        if ( node->parse( value, issues ) == false )
            return false;
        if ( VectorUtil::findBy<&RigNode::getName>( _listNode, node->getName() ) != nullptr )
        {
            issues.addError( "RigAsset.RigDuplicateNodeName", "duplicate node name '%#'", node->getName().c_str() );
            return false;
        }
        _listNode.push_back( std::move( node ) );
        return true;
    }

    SW_SHARED_ASSET_CACHE( RigAsset, RigAsset, RigAsset::kAssetType.withLoader( AssetTypeLoader::of<RigAsset>( MemoryTag::Animation ) ) );
} // namespace sw
