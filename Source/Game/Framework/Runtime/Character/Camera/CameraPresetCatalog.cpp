#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Foundation/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        struct CameraPresetInternal
        {
            static constexpr const utf8* kAnyPreset = "*";

            /**
             * @brief 블렌드 속성(스키마 `BlendCurveDef`)과 `<Key>` 자식을 읽습니다. 적지 않은 칸은 @p inoutBlend 의 것이 남습니다(카탈로그 `<DefaultBlend>`).
             * @details 키는 시간 순이어야 한다 — 순서가 틀린 데이터를 고쳐 쓰지 않고 오류다. @p listHandRead 는 블렌드 표 줄의 `from` · `to` 다.
             */
            [[nodiscard]] static bool readBlend( const XMLNode& node, BlendCurveDef& inoutBlend, ValidationContext& context,
                                                 std::initializer_list<string_view> listHandRead = {} )
            {
                bool    bValid  = XMLFields::overlayProperties( node, inoutBlend, context, listHandRead );
                XMLNode keyNode = node.findChild( "Key" );
                if ( keyNode.isValid() )
                    inoutBlend._listCustomKey.clear();
                for ( ; keyNode; keyNode = keyNode.findNextSibling( "Key" ) )
                {
                    auto [key, bKeyRead] = XMLFields::readProperties<BlendCurveKey>( keyNode, context );
                    if ( bKeyRead == false )
                    {
                        bValid = false;
                        continue;
                    }
                    if ( inoutBlend._listCustomKey.empty() == false && key._time < inoutBlend._listCustomKey.back()._time )
                    {
                        context.addError( "CameraPreset.KeysNotTimeOrder", "<%#> keys are not in time order", node.getName() );
                        bValid = false;
                    }
                    inoutBlend._listCustomKey.push_back( key );
                }
                return bValid;
            }

            /** @brief 렌즈를 읽습니다. 먼 면은 가까운 면보다 멀어야 합니다. */
            [[nodiscard]] static PropertyReadResult<CameraLensDef> readLens( const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraLensDef> read = XMLFields::readProperties<CameraLensDef>( node, context );
                const CameraLensDef&              lens = read._value;
                if ( lens._farPlane <= lens._nearPlane )
                {
                    context.addError( "CameraPreset.LensFarPlaneMustBeyond", "<Lens> farPlane %# must be beyond nearPlane %#", lens._farPlane, lens._nearPlane );
                    read._bValid = false;
                }
                return read;
            }

            /** @brief 제한 상자를 읽습니다. `bounds` 를 켰으면 두 모서리를 모두 적어야 하고, 피치 범위는 뒤집히지 않아야 합니다. */
            [[nodiscard]] static PropertyReadResult<CameraConfinerDef> readConfiner( const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraConfinerDef> read     = XMLFields::readProperties<CameraConfinerDef>( node, context );
                const CameraConfinerDef&              confiner = read._value;
                if ( confiner._bBounds && ( confiner._boundsMin.has_value() == false || confiner._boundsMax.has_value() == false ) )
                {
                    context.addError( "CameraPreset.ConfinerBoundsTrueNeeds", "<Confiner bounds=\"true\"> needs both boundsMin and boundsMax" );
                    read._bValid = false;
                }
                if ( confiner._pitchMax < confiner._pitchMin )
                {
                    context.addError( "CameraPreset.ConfinerPitchMaxBelowPitchMin", "<Confiner> pitchMax %# is below pitchMin %#", confiner._pitchMax.degrees(), confiner._pitchMin.degrees() );
                    read._bValid = false;
                }
                return read;
            }

            /** @brief 프레이밍을 읽습니다. 소프트 존은 데드 존보다 작을 수 없습니다. */
            [[nodiscard]] static PropertyReadResult<CameraFramingDef> readFraming( const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraFramingDef> read        = XMLFields::readProperties<CameraFramingDef>( node, context );
                const CameraFramingDef&              framing     = read._value;
                const bool                           bSoftInDead = framing._softZone._x < framing._deadZone._x || framing._softZone._y < framing._deadZone._y;
                if ( bSoftInDead )
                {
                    context.addError( "CameraPreset.FramingSoftZoneMustNot", "<Framing> softZone must not be smaller than deadZone" );
                    read._bValid = false;
                }
                return read;
            }

            /** @brief 돌리 경로를 읽습니다. `<Point>` 의 `position` 은 필수이고 점은 둘 이상이어야 합니다. */
            [[nodiscard]] static PropertyReadResult<CameraDollyDef> readDolly( const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraDollyDef> read      = XMLFields::readProperties<CameraDollyDef>( node, context );
                CameraDollyDef&                    dolly     = read._value;
                XMLNode                            pointNode = node.findChild( "Point" );
                if ( pointNode.isValid() )
                    dolly._listPoint.clear();
                for ( ; pointNode; pointNode = pointNode.findNextSibling( "Point" ) )
                {
                    auto [point, bPointRead] = XMLFields::readProperties<CameraDollyPointParams>( pointNode, context );
                    if ( bPointRead )
                        dolly._listPoint.push_back( point._position );
                    else
                        read._bValid = false;
                }
                if ( dolly._listPoint.size() < 2 )
                {
                    context.addError( "CameraPreset.DollyNeedsLeastTwo", "<Dolly> needs at least two <Point>" );
                    read._bValid = false;
                }
                return read;
            }

            /** @brief 프리셋 하나를 읽습니다. 섹션마다 스키마(Def 의 초기값 · `Min`/`Max`)로 읽고, 오류가 하나라도 있으면 false 입니다(오류는 `readProperties` 가 이름과 함께 알린다). */
            [[nodiscard]] static bool readPreset( const XMLNode& node, CameraPresetDef& inoutDef, ValidationContext& context )
            {
                bool bValid = true; // 머리 칸(id · 모르는 속성)은 부르는 쪽이 CameraPresetHeadParams 로 읽었다
                for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
                {
                    const utf8* pName = child.getName();
                    if ( XMLNode::isSameName( pName, "View" ) )
                    {
                        auto [view, bViewRead] = XMLFields::readProperties<CameraViewDef>( child, context );
                        inoutDef._view         = std::move( view );
                        bValid                 = bViewRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Lens" ) )
                    {
                        auto [lens, bLensRead] = readLens( child, context );
                        inoutDef._lens         = std::move( lens );
                        bValid                 = bLensRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Damping" ) )
                    {
                        auto [damping, bDampingRead] = XMLFields::readProperties<CameraDampingDef>( child, context );
                        inoutDef._damping            = std::move( damping );
                        bValid                       = bDampingRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "BlendIn" ) )
                    {
                        bValid = readBlend( child, inoutDef._blendIn, context ) && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Input" ) )
                    {
                        auto [input, bInputRead] = XMLFields::readProperties<CameraInputDef>( child, context );
                        inoutDef._input          = std::move( input );
                        bValid                   = bInputRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Confiner" ) )
                    {
                        auto [confiner, bConfinerRead] = readConfiner( child, context );
                        inoutDef._confiner             = std::move( confiner );
                        bValid                         = bConfinerRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Framing" ) )
                    {
                        auto [framing, bFramingRead] = readFraming( child, context );
                        inoutDef._framing            = std::move( framing );
                        bValid                       = bFramingRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Collision" ) )
                    {
                        // 섹션이 있으면 켜진다 — `enabled` 를 따로 적지 않는다.
                        auto [collision, bCollisionRead] = XMLFields::readProperties<CameraCollisionDef>( child, context );
                        inoutDef._collision              = std::move( collision );
                        bValid                           = bCollisionRead && bValid;
                        inoutDef._collision._bEnabled    = SW_TRUE;
                        // 레이어를 코드가 짐작하지 않는다 — 없으면 암이 조용히 아무것에도 안 걸리거나 엉뚱한 것에 걸린다(감사 G-11).
                        if ( inoutDef._collision._listLayer.empty() )
                        {
                            context.addError( "CameraPreset.CollisionNeedsLayers", "preset '%#' <Collision> needs layers (the physics layers that block the arm)",
                                              inoutDef._id.c_str() );
                            bValid = false;
                        }
                    }
                    else if ( XMLNode::isSameName( pName, "Occlusion" ) )
                    {
                        // 섹션이 있으면 흐린다 — `mode` 를 적지 않으면 Fade 다. 레이어는 `<Collision>` 과 같은 까닭으로 반드시 적는다.
                        // 섹션이 있을 때의 기본값 Fade 는 부르는 쪽이 정한 값이라 새 값에 넣고 덮어 읽는다(형식 기본값은 섹션이 없을 때의 None).
                        CameraOcclusionDef occlusion;
                        occlusion._mode     = CameraOcclusionMode::Fade;
                        bValid              = XMLFields::overlayProperties( child, occlusion, context ) && bValid;
                        inoutDef._occlusion = occlusion;
                        if ( inoutDef._occlusion._listLayer.empty() )
                        {
                            context.addError( "CameraPreset.OcclusionNeedsLayers", "preset '%#' <Occlusion> needs layers (the physics layers whose objects fade)", inoutDef._id.c_str() );
                            bValid = false;
                        }
                    }
                    else if ( XMLNode::isSameName( pName, "Noise" ) )
                    {
                        auto [noise, bNoiseRead] = XMLFields::readProperties<CameraNoiseDef>( child, context );
                        inoutDef._noise          = std::move( noise );
                        bValid                   = bNoiseRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "HeadBob" ) )
                    {
                        auto [headBob, bHeadBobRead] = XMLFields::readProperties<CameraHeadBobDef>( child, context );
                        inoutDef._headBob            = std::move( headBob );
                        bValid                       = bHeadBobRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Sweep" ) )
                    {
                        auto [sweep, bSweepRead] = XMLFields::readProperties<CameraSweepDef>( child, context );
                        inoutDef._sweep          = std::move( sweep );
                        bValid                   = bSweepRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "Dolly" ) )
                    {
                        auto [dolly, bDollyRead] = readDolly( child, context );
                        inoutDef._dolly          = std::move( dolly );
                        bValid                   = bDollyRead && bValid;
                    }
                    else if ( XMLNode::isSameName( pName, "PostProcess" ) )
                    {
                        auto [postProcess, bPostProcessRead] = XMLFields::readProperties<PostProcessValues>( child, context );
                        inoutDef._postProcess                = std::move( postProcess );
                        bValid                               = bPostProcessRead && bValid;
                    }
                    else
                    {
                        context.addError( "Camera.PresetUnknownSection", "preset '%#' has unknown section <%#>", inoutDef._id.c_str(), pName );
                        bValid = false;
                    }
                }
                return bValid;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    float32 CameraLensDef::computeFieldOfViewY() const
    {
        if ( _focalLength <= 0.0f )
            return _fieldOfViewY.radians();
        // 핀홀 렌즈 — 센서 높이의 절반을 초점 길이로 나눈 각의 두 배다.
        return 2.0f * MathUtil::atan2( _sensorSize._y * 0.5f, _focalLength );
    }

    float32 computeDampingAlpha( Duration timeConstant, float32 deltaTime )
    {
        if ( timeConstant <= Duration::zero() || deltaTime <= 0.0f )
            return timeConstant <= Duration::zero() ? 1.0f : 0.0f;
        return 1.0f - ::expf( -deltaTime / timeConstant.toSecondsFloat32() );
    }

    CameraPose CameraPose::damp( const CameraPose& current, const CameraPose& target, const CameraDampingDef& damping, float32 deltaTime )
    {
        CameraPose pose = target;
        pose._position  = float3::lerp( current._position, target._position, computeDampingAlpha( damping._positionTimeSeconds, deltaTime ) );
        pose._rotation  = quaternion::slerp( current._rotation, target._rotation, computeDampingAlpha( damping._orientationTimeSeconds, deltaTime ) );
        return pose;
    }

    CameraPresetCatalog::CameraPresetCatalog()
        : _listBlendRule{}
        , _listContext{}
        , _defaultBlend{}
    {
    }

    void CameraPresetCatalog::addBlendRule( const CameraBlendRule& rule )
    {
        _listBlendRule.push_back( rule );
    }

    void CameraPresetCatalog::clear()
    {
        GameCatalog<CameraPresetDef, XMLCatalog<CameraPresetCatalog>>::clear();
        _listBlendRule.clear();
        _listContext.clear();
        _defaultBlend = BlendCurveDef{};
    }

    const CameraContextDef* CameraPresetCatalog::findContext( const hashed_string& name ) const
    {
        for ( const CameraContextDef& context : _listContext )
        {
            if ( context._name == name )
                return &context;
        }
        return nullptr;
    }

    hashed_string CameraPresetCatalog::resolveContextPreset( const hashed_string& selected, const vector<hashed_string>& listActive ) const
    {
        const hashed_string     any( CameraPresetInternal::kAnyPreset );
        const CameraContextDef* pWinner = nullptr;
        const hashed_string*    pTo     = nullptr;
        for ( const CameraContextDef& context : _listContext )
        {
            const bool bLowerPriority = pWinner != nullptr && context._priority <= pWinner->_priority;
            if ( bLowerPriority || VectorUtil::contains( listActive, context._name ) == false )
                continue;
            for ( const CameraContextMap& map : context._listMap )
            {
                if ( map._from != selected && map._from != any )
                    continue;
                pWinner = &context;
                pTo     = &map._to;
                break;
            }
        }
        return pTo != nullptr ? *pTo : selected;
    }

    bool CameraPresetCatalog::isContextPreset( const hashed_string& id ) const
    {
        for ( const CameraContextDef& context : _listContext )
        {
            for ( const CameraContextMap& map : context._listMap )
            {
                if ( map._to == id )
                    return true;
            }
        }
        return false;
    }

    const BlendCurveDef& CameraPresetCatalog::getBlend( const hashed_string& from, const hashed_string& to ) const
    {
        const hashed_string  any( CameraPresetInternal::kAnyPreset );
        const BlendCurveDef* pFromAny = nullptr;
        const BlendCurveDef* pToAny   = nullptr;
        for ( const CameraBlendRule& rule : _listBlendRule )
        {
            const bool bFromMatches = rule._from == from;
            const bool bToMatches   = rule._to == to;
            if ( bFromMatches && bToMatches )
                return rule._blend;
            const bool bFromAnyMatch = pFromAny == nullptr && rule._from == any && bToMatches;
            if ( bFromAnyMatch )
                pFromAny = &rule._blend;
            const bool bToAnyMatch = pToAny == nullptr && bFromMatches && rule._to == any;
            if ( bToAnyMatch )
                pToAny = &rule._blend;
        }
        if ( pFromAny != nullptr )
            return *pFromAny;
        if ( pToAny != nullptr )
            return *pToAny;
        const CameraPresetDef* pTarget = find( to );
        return pTarget != nullptr ? pTarget->_blendIn : _defaultBlend;
    }

    uint32 CameraPresetCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 기본 블렌드를 먼저 — `<BlendIn>` 이 없는 프리셋이 이 값으로 시작한다.
        using Element                          = XMLCatalogElement<CameraPresetCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CameraPresetCatalog::loadDefaultBlend>( "DefaultBlend" ).uncounted(),
            Element::of<&CameraPresetCatalog::loadPreset>( "Preset" ),
            Element::of<&CameraPresetCatalog::loadBlendRule>( "Blend" ).uncounted(),
            Element::of<&CameraPresetCatalog::loadContext>( "Context" ).uncounted(),
        };
        const uint32 loadedCount = XMLCatalogReadResult::readInTableOrder( *this, root, context, kArrElement )._loadedCount;
        validateContextList( context.getSourceLabel() );
        return loadedCount;
    }

    bool CameraPresetCatalog::loadDefaultBlend( const XMLNode& node, ValidationContext& context )
    {
        if ( CameraPresetInternal::readBlend( node, _defaultBlend, context ) )
            return true;
        context.addError( "CameraPreset.DefaultBlendInvalidParams", "<DefaultBlend> has invalid fields" );
        return false;
    }

    bool CameraPresetCatalog::loadPreset( const XMLNode& node, ValidationContext& context )
    {
        auto [head, bHeadRead] = XMLFields::readProperties<CameraPresetHeadParams>( node, context );
        if ( bHeadRead == false )
            return false;
        const utf8* const pID = head._id.c_str();
        CameraPresetDef   def;
        def._id      = head._id;
        def._blendIn = _defaultBlend;
        if ( CameraPresetInternal::readPreset( node, def, context ) == false )
        {
            // 틀린 값으로 반쯤 읽은 프리셋을 쓰지 않는다 — 켜려는 쪽이 없는 id 로 알게 된다.
            context.addError( "CameraPreset.PresetInvalidFieldsSkipped", "preset '%#' has invalid fields - skipped", pID );
            return false;
        }
        add( def );
        return true;
    }

    bool CameraPresetCatalog::loadBlendRule( const XMLNode& node, ValidationContext& context )
    {
        const utf8* pFrom = node.findAttribute( "from" );
        const utf8* pTo   = node.findAttribute( "to" );
        if ( StringUtil::isNullOrEmpty( pFrom ) || StringUtil::isNullOrEmpty( pTo ) )
        {
            context.addError( "CameraPreset.BlendNeedsBothSkipped", "<Blend> needs both from and to - skipped" );
            return false;
        }
        CameraBlendRule rule;
        rule._from  = hashed_string( pFrom );
        rule._to    = hashed_string( pTo );
        rule._blend = _defaultBlend;
        if ( CameraPresetInternal::readBlend( node, rule._blend, context, { "from", "to" } ) == false )
        {
            context.addError( "CameraPreset.BlendInvalidFieldsSkipped", "<Blend from=\"%#\" to=\"%#\"> has invalid fields - skipped", pFrom, pTo );
            return false;
        }
        addBlendRule( rule );
        return true;
    }

    bool CameraPresetCatalog::loadContext( const XMLNode& node, ValidationContext& issues )
    {
        auto [head, bHeadRead] = XMLFields::readProperties<CameraContextParams>( node, issues );
        if ( bHeadRead == false )
            return false;
        if ( findContext( head._name ) != nullptr )
        {
            issues.addError( "CameraPreset.ContextDefinedTwice", "context '%#' is defined twice - skipped", head._name.c_str() );
            return false;
        }
        CameraContextDef context;
        context._name     = head._name;
        context._action   = head._action;
        context._priority = head._priority;
        bool bValid       = true;
        for ( XMLNode mapNode = node.findChild( "Map" ); mapNode; mapNode = mapNode.findNextSibling( "Map" ) )
        {
            auto [map, bMapRead] = XMLFields::readProperties<CameraContextMap>( mapNode, issues );
            if ( bMapRead )
                context._listMap.push_back( map );
            else
                bValid = false;
        }
        if ( bValid == false || context._listMap.empty() )
        {
            issues.addError( "CameraPreset.ContextNeedsMaps", "context '%#' needs one or more valid <Map from to> - skipped", head._name.c_str() );
            return false;
        }
        _listContext.push_back( std::move( context ) );
        return true;
    }

    void CameraPresetCatalog::validateContextList( string_view sourceName )
    {
        const hashed_string any( CameraPresetInternal::kAnyPreset );
        for ( CameraContextDef& context : _listContext )
        {
            VectorUtil::removeIf( context._listMap, [&]( const CameraContextMap& map )
            {
                const bool bUnknownFrom = map._from != any && find( map._from ) == nullptr;
                const bool bUnknownTo   = find( map._to ) == nullptr;
                if ( bUnknownFrom || bUnknownTo )
                {
                    SW_LOG_ERROR_ID( "CameraPreset.ContextUnknownPreset", "%#: context '%#' maps '%#' -> '%#', which is not a preset here - line skipped", sourceName, context._name.c_str(),
                                     map._from.c_str(), map._to.c_str() );
                }
                return bUnknownFrom || bUnknownTo;
            } );
        }
    }
} // namespace sw

namespace sw
{
    /** @brief `CameraPresetCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( CameraPresets, CameraPresetCatalog, SW_GAME_API, CameraPresetCatalog::kAssetType.withLoader( AssetTypeLoader::of<CameraPresetCatalog>( MemoryTag::Game ) ) );
} // namespace sw
