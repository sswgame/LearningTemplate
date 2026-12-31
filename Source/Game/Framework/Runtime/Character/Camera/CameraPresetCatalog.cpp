#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Noise.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 프리셋 머리(`<Preset id>`)의 칸입니다. 섹션(`<View>` · `<Lens>` …)은 자식 원소다. */
    REFLECT()
    struct CameraPresetHeadParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
    };

    /** @brief 돌리 경로의 점(`<Point position/>`)입니다. */
    REFLECT()
    struct CameraDollyPointParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Units = m )
        float3 _position{};
    };

    /** @brief `<Dolly>` 의 칸입니다. 경로 칸에 점 줄(`<Point>`)을 더합니다(읽은 뒤 `_listPoint` 로 옮긴다). */
    REFLECT()
    struct CameraDollyParams : public CameraDollyDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Point" )
        vector<CameraDollyPointParams> _listPointRow{};
    };

    /** @brief 상황(`<Context name priority action>`)의 칸입니다. 바꿀 프리셋은 자식 `<Map from to>` 다. */
    REFLECT()
    struct CameraContextParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{}; ///< 게임 코드(`CameraDirectorComponent::setContext`)와 데이터가 부르는 이름(Aim · Vehicle · Indoor …)
        PROPERTY( Required )
        int32 _priority{ 0 }; ///< 켜진 상황이 여럿이면 큰 쪽이 이긴다. 같으면 먼저 적은 쪽
        PROPERTY()
        hashed_string _action{}; ///< 비어 있지 않으면 이 입력 맵 액션을 누르고 있는 동안 상황이 켜진다(입력을 읽는 디렉터만)
        PROPERTY( XMLForm = Repeated, Name = "Map" )
        vector<CameraContextMap> _listMap{};
    };

    /** @brief `<Blend>` 줄의 스키마입니다. 블렌드 칸에 두 끝 프리셋 이름을 더한다(읽은 뒤 `CameraPresetCatalog::BlendRule` 로 옮긴다). */
    REFLECT()
    struct CameraBlendRuleParams : public BlendCurveDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Required )
        hashed_string _to{};
    };

    namespace
    {

        struct CameraPresetCatalogInternal
        {
            /** @brief 채널마다 시드를 이만큼 떨어뜨린다 — 여섯 채널이 같은 잡음을 따라가지 않게. */
            static constexpr uint32 kChannelSeedStride = RandomMix::kGoldenRatio32;
            /** @brief 채널마다 시간을 조금씩 어긋나게 한다 — 시드만 다르면 정수 자리(값 0)가 모든 채널에서 같은 때 온다. */
            static constexpr float32 kChannelTimeOffset = 17.31f;

            static constexpr const utf8* kAnyPreset = "*";

            /** @brief 한 스텝의 진동각(rad)이 이보다 작으면 사인 · 지수 차 대신 급수로 풉니다 — 임계 감쇠에서는 나누는 진동수가 0 이고, 그 가까이에서는 비슷한 두 지수를 빼 자릿수를 잃는다. */
            static constexpr float32 kMinSpringPhase = 1.0e-2f;
            /** @brief 사인 급수 둘째 항의 분모(3!)입니다. */
            static constexpr float32 kThreeFactorial = 6.0f;

            /** @brief 스프링 운동 방정식의 정확한 해로 한 스텝 나아갑니다(`CameraSpringDef::step`). 축마다 같은 식이라 스칼라와 벡터가 한 벌을 쓴다. */
            template <typename TValue>
            static void stepSpring( const CameraSpringDef& spring, TValue& inoutOffset, TValue& inoutVelocity, const TValue& targetMove, float32 deltaTime )
            {
                if ( spring._stiffness <= 0.0f )
                {
                    inoutOffset   = TValue{};
                    inoutVelocity = TValue{};
                    return;
                }
                if ( deltaTime <= 0.0f )
                {
                    inoutOffset = inoutOffset - targetMove;
                    return;
                }
                const float32 ratio          = spring._dampingRatio;
                const float32 frequency      = MathUtil::sqrt( spring._stiffness );
                const float32 decay          = ratio * frequency;
                const float32 discriminant   = ratio * ratio - 1.0f;
                const float32 swingFrequency = frequency * MathUtil::sqrt( MathUtil::abs( discriminant ) );
                const float32 phase          = swingFrequency * deltaTime;
                // 자리 1 · 속도 0 에서 시작한 해가 even + decay × odd, 자리 0 · 속도 1 에서 시작한 해가 odd 다.
                float32 even = MathUtil::exp( -decay * deltaTime );
                float32 odd  = even * deltaTime;
                if ( phase < kMinSpringPhase )
                {
                    const float32 phaseSquared = discriminant < 0.0f ? -phase * phase : phase * phase;
                    even *= 1.0f + phaseSquared / 2.0f;           // cos · cosh 의 둘째 항까지
                    odd *= 1.0f + phaseSquared / kThreeFactorial; // sin · sinh 를 진동각으로 나눈 것의 둘째 항까지
                }
                else if ( discriminant < 0.0f )
                {
                    odd  = even * MathUtil::sin( phase ) / swingFrequency;
                    even = even * MathUtil::cos( phase );
                }
                else
                {
                    const float32 slow = MathUtil::exp( -frequency * deltaTime / ( ratio + MathUtil::sqrt( discriminant ) ) ); // decay - swingFrequency 를 그대로 빼면 감쇠비가 클 때 자릿수를 잃는다
                    const float32 fast = MathUtil::exp( -( decay + swingFrequency ) * deltaTime );
                    even               = ( slow + fast ) * 0.5f;
                    odd                = ( slow - fast ) / ( 2.0f * swingFrequency );
                }
                // 등속 목표를 따라가는 정상 상태(목표 속도로 가며 lag 만큼 뒤처진 자리)에서 본 어긋남만 줄어든다.
                const TValue targetVelocity = targetMove * ( 1.0f / deltaTime );
                const TValue lag            = targetVelocity * ( 2.0f * ratio / frequency );
                const TValue offset         = inoutOffset + lag;
                const TValue velocity       = inoutVelocity - targetVelocity;
                inoutOffset                 = offset * ( even + decay * odd ) + velocity * odd - lag;
                inoutVelocity               = velocity * ( even - decay * odd ) - offset * ( spring._stiffness * odd ) + targetVelocity;
            }

            /**
             * @brief 블렌드(스키마 `BlendCurveDef` — 속성과 `<Key>` 자식)를 읽습니다. 적지 않은 칸은 @p inoutBlend 의 것이 남습니다(카탈로그 `<DefaultBlend>`).
             * @details 키는 시간 순이어야 한다 — 순서가 틀린 데이터를 고쳐 쓰지 않고 오류다. 블렌드 표 줄은 두 끝 이름이 더 있는 `CameraBlendRuleParams` 로 읽는다.
             */
            template <typename TBlend>
            [[nodiscard]] static bool readBlend( const XMLNode& node, TBlend& inoutBlend, ValidationContext& context )
            {
                if ( XMLFields::overlayProperties( node, inoutBlend, context ) == false )
                    return false;
                const bool bTimeOrder = std::is_sorted( inoutBlend._listCustomKey.begin(), inoutBlend._listCustomKey.end(), []( const BlendCurveKey& left, const BlendCurveKey& right )
                { return left._time < right._time; } );
                if ( bTimeOrder == false )
                    context.addError( "CameraPreset.KeysNotTimeOrder", "<%#> keys are not in time order", node.getName() );
                return bTimeOrder;
            }

            /** @brief 렌즈를 읽습니다. 먼 면은 가까운 면보다 멀어야 합니다. */
            [[nodiscard]] static bool readLens( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraLensDef> read = XMLFields::readProperties<CameraLensDef>( node, context );
                const CameraLensDef&              lens = read._value;
                if ( lens._farPlane <= lens._nearPlane )
                {
                    context.addError( "CameraPreset.LensFarPlaneMustBeyond", "<Lens> farPlane %# must be beyond nearPlane %#", lens._farPlane, lens._nearPlane );
                    read._bValid = false;
                }
                inoutDef._lens = read._value;
                return read._bValid;
            }

            /** @brief 제한 상자를 읽습니다. `bounds` 를 켰으면 두 모서리를 모두 적어야 하고, 상자 · 줌 · 피치 범위는 뒤집히지 않아야 합니다. */
            [[nodiscard]] static bool readConfiner( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraConfinerDef> read         = XMLFields::readProperties<CameraConfinerDef>( node, context );
                const CameraConfinerDef&              confiner     = read._value;
                const bool                            bBoundsGiven = confiner._boundsMin.has_value() && confiner._boundsMax.has_value();
                if ( confiner._bBounds && bBoundsGiven == false )
                {
                    context.addError( "CameraPreset.ConfinerBoundsTrueNeeds", "<Confiner bounds=\"true\"> needs both boundsMin and boundsMax" );
                    read._bValid = false;
                }
                // 뒤집힌 상자 · 줌 범위는 MathUtil::clamp 가 축마다 한쪽 끝으로 붙여 카메라가 상자 밖 모서리에 박힌다
                const bool bBoundsInverted = confiner._boundsMin.has_value() && confiner._boundsMax.has_value() &&
                                             ( confiner._boundsMin->_x > confiner._boundsMax->_x || confiner._boundsMin->_y > confiner._boundsMax->_y ||
                                               confiner._boundsMin->_z > confiner._boundsMax->_z );
                if ( bBoundsInverted )
                {
                    context.addError( "CameraPreset.ConfinerBoundsInverted", "<Confiner> boundsMin must not be above boundsMax on any axis" );
                    read._bValid = false;
                }
                const bool bZoomRange = 0.0f < confiner._zoomMin && 0.0f < confiner._zoomMax; ///< 0 은 그 끝을 묶지 않는다(clampZoom)
                if ( bZoomRange && confiner._zoomMax < confiner._zoomMin )
                {
                    context.addError( "CameraPreset.ConfinerZoomMaxBelowZoomMin", "<Confiner> zoomMax %# is below zoomMin %#", confiner._zoomMax, confiner._zoomMin );
                    read._bValid = false;
                }
                if ( confiner._pitchMax < confiner._pitchMin )
                {
                    context.addError( "CameraPreset.ConfinerPitchMaxBelowPitchMin", "<Confiner> pitchMax %# is below pitchMin %#", confiner._pitchMax.degrees(), confiner._pitchMin.degrees() );
                    read._bValid = false;
                }
                inoutDef._confiner = read._value;
                return read._bValid;
            }

            /** @brief 프레이밍을 읽습니다. 소프트 존은 데드 존보다 작을 수 없습니다. */
            [[nodiscard]] static bool readFraming( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraFramingDef> read        = XMLFields::readProperties<CameraFramingDef>( node, context );
                const CameraFramingDef&              framing     = read._value;
                const bool                           bSoftInDead = framing._softZone._x < framing._deadZone._x || framing._softZone._y < framing._deadZone._y;
                if ( bSoftInDead )
                {
                    context.addError( "CameraPreset.FramingSoftZoneMustNot", "<Framing> softZone must not be smaller than deadZone" );
                    read._bValid = false;
                }
                inoutDef._framing = read._value;
                return read._bValid;
            }

            /** @brief 돌리 경로를 읽습니다. `<Point>` 의 `position` 은 필수이고 점은 둘 이상이어야 합니다. */
            [[nodiscard]] static bool readDolly( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<CameraDollyParams> read  = XMLFields::readProperties<CameraDollyParams>( node, context );
                CameraDollyParams&                    dolly = read._value;
                if ( dolly._listPointRow.empty() == false )
                    dolly._listPoint.clear();
                for ( const CameraDollyPointParams& point : dolly._listPointRow )
                {
                    dolly._listPoint.push_back( point._position );
                }
                if ( dolly._listPoint.size() < 2 )
                {
                    context.addError( "CameraPreset.DollyNeedsLeastTwo", "<Dolly> needs at least two <Point>" );
                    read._bValid = false;
                }
                inoutDef._dolly = static_cast<CameraDollyDef&&>( dolly );
                return read._bValid;
            }

            /** @brief 진입 블렌드(`<BlendIn>`)를 읽습니다. 적지 않은 칸은 카탈로그 기본 블렌드에서 온 값이 남는다. */
            [[nodiscard]] static bool readBlendIn( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context ) { return readBlend( node, inoutDef._blendIn, context ); }

            /** @brief 충돌 암(`<Collision>`)을 읽습니다. 섹션이 있으면 켜진다(`enabled` 를 따로 적지 않는다). */
            [[nodiscard]] static bool readCollision( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                auto [collision, bValid]      = XMLFields::readProperties<CameraCollisionDef>( node, context );
                inoutDef._collision           = std::move( collision );
                inoutDef._collision._bEnabled = SW_TRUE;
                // 레이어를 코드가 짐작하지 않는다 — 없으면 암이 조용히 아무것에도 안 걸리거나 엉뚱한 것에 걸린다(감사 G-11).
                if ( inoutDef._collision._listLayer.empty() )
                {
                    context.addError( "CameraPreset.CollisionNeedsLayers", "preset '%#' <Collision> needs layers (the physics layers that block the arm)", inoutDef._id.c_str() );
                    return false;
                }
                return bValid;
            }

            /** @brief 가림 처리(`<Occlusion>`)를 읽습니다. 섹션이 있으면 흐린다 — `mode` 를 적지 않으면 Fade 다. 레이어는 `<Collision>` 과 같은 까닭으로 반드시 적는다. */
            [[nodiscard]] static bool readOcclusion( CameraPresetDef& inoutDef, const XMLNode& node, ValidationContext& context )
            {
                // 섹션이 있을 때의 기본값 Fade 는 부르는 쪽이 정한 값이라 새 값에 넣고 덮어 읽는다(형식 기본값은 섹션이 없을 때의 None).
                CameraOcclusionDef occlusion;
                occlusion._mode     = CameraOcclusionMode::Fade;
                const bool bValid   = XMLFields::overlayProperties( node, occlusion, context );
                inoutDef._occlusion = std::move( occlusion );
                if ( inoutDef._occlusion._listLayer.empty() )
                {
                    context.addError( "CameraPreset.OcclusionNeedsLayers", "preset '%#' <Occlusion> needs layers (the physics layers whose objects fade)", inoutDef._id.c_str() );
                    return false;
                }
                return bValid;
            }

            /**
             * @brief 프리셋 하나의 섹션을 읽습니다. 섹션마다 스키마(Def 의 초기값 · `Min`/`Max`)로 읽고, 오류가 하나라도 있으면 false 입니다(오류는 `readProperties` 가 이름과 함께 알린다).
             * @details 섹션은 하나씩만 적는다(`once`). 두 번 적으면 뒤의 것이 앞의 것을 말없이 덮지 않고 오류다.
             */
            [[nodiscard]] static bool readPreset( const XMLNode& node, const XMLSourceText& source, CameraPresetDef& inoutDef, ValidationContext& context )
            {
                // 머리 칸(id · 모르는 속성)은 부르는 쪽이 CameraPresetHeadParams 로 읽었다
                using Element                          = XMLCatalogElement<CameraPresetDef>;
                static constexpr Element kArrElement[] = {
                    Element::of<&CameraPresetDef::_view>( CameraPresetCatalog::kViewElement ).once(),
                    Element::of<&readLens>( "Lens" ).once(),
                    Element::of<&CameraPresetDef::_damping>( "Damping" ).once(),
                    Element::of<&readBlendIn>( "BlendIn" ).once(),
                    Element::of<&CameraPresetDef::_input>( "Input" ).once(),
                    Element::of<&readConfiner>( "Confiner" ).once(),
                    Element::of<&readFraming>( "Framing" ).once(),
                    Element::of<&readCollision>( "Collision" ).once(),
                    Element::of<&readOcclusion>( "Occlusion" ).once(),
                    Element::of<&CameraPresetDef::_noise>( "Noise" ).once(),
                    Element::of<&CameraPresetDef::_headBob>( "HeadBob" ).once(),
                    Element::of<&CameraPresetDef::_sweep>( "Sweep" ).once(),
                    Element::of<&readDolly>( "Dolly" ).once(),
                    Element::of<&CameraPresetDef::_postProcess>( "PostProcess" ).once(),
                };
                return XMLElementReadResult::readChildren( inoutDef, node, context, kArrElement, source ).isClean();
            }
        };
    } // namespace

    const CameraPresetModeInfo& CameraPresetModeInfo::get( CameraPresetMode mode )
    {
        return EnumNameCache::getEnumData<CameraPresetModeInfo>( mode );
    }

    float32 CameraLensDef::computeFieldOfViewY() const
    {
        if ( _focalLength <= 0.0f )
            return _fieldOfViewY.radians();
        // 핀홀 렌즈 — 센서 높이의 절반을 초점 길이로 나눈 각의 두 배다.
        return 2.0f * MathUtil::atan2( _sensorSize._y * 0.5f, _focalLength );
    }

    void CameraLensDef::validateRead( ValidationContext& context ) const
    {
        // 초점 길이를 적지 않았으면 `_fieldOfViewY` 의 칸 범위가 이미 막았다.
        if ( _focalLength <= 0.0f )
            return;
        const float32 fieldOfViewY = computeFieldOfViewY();
        if ( CameraFieldOfView::isInRange( fieldOfViewY ) )
            return;
        context.addError( "CameraLens.FieldOfViewOutOfRange", "focal length %# mm on a %# mm high sensor gives a vertical field of view of %# radians, outside %#..%#", _focalLength,
                          _sensorSize._y, fieldOfViewY, CameraFieldOfView::kMinRadians, CameraFieldOfView::kMaxRadians );
    }

    CameraSpringDef CameraSpringDef::makeCriticalDamping( Duration lag )
    {
        CameraSpringDef spring;
        if ( lag <= Duration::zero() )
            return spring;
        const float32 frequency = 2.0f / lag.toSecondsFloat32();
        spring._stiffness       = frequency * frequency;
        return spring;
    }

    void CameraSpringDef::step( float32& inoutOffset, float32& inoutVelocity, float32 targetMove, float32 deltaTime ) const
    {
        CameraPresetCatalogInternal::stepSpring( *this, inoutOffset, inoutVelocity, targetMove, deltaTime );
    }

    void CameraSpringDef::step( float3& inoutOffset, float3& inoutVelocity, const float3& targetMove, float32 deltaTime ) const
    {
        CameraPresetCatalogInternal::stepSpring( *this, inoutOffset, inoutVelocity, targetMove, deltaTime );
    }

    float32 CameraPresetCatalog::computeDampingAlpha( Duration timeConstant, float32 deltaTime )
    {
        if ( timeConstant <= Duration::zero() || deltaTime <= 0.0f )
            return timeConstant <= Duration::zero() ? 1.0f : 0.0f;
        return 1.0f - MathUtil::exp( -deltaTime / timeConstant.toSecondsFloat32() );
    }

    CameraShakeOffset CameraNoiseDef::computeOffset( float32 time ) const
    {
        const CameraNoiseDef& noise = *this;
        CameraShakeOffset     offset{};
        if ( noise._frequency <= 0.0f )
            return offset;
        const float32 position = time * noise._frequency;
        float32       arrValue[6]{};
        for ( uint32 channel = 0; channel < 6; ++channel )
        {
            const uint32  seed    = noise._seed + ( channel + 1u ) * CameraPresetCatalogInternal::kChannelSeedStride;
            const float32 shifted = position + static_cast<float32>( channel ) * CameraPresetCatalogInternal::kChannelTimeOffset;
            arrValue[channel]     = Noise::samplePerlin1D( shifted, seed );
        }
        offset._position = float3{ arrValue[0] * noise._positionAmplitude._x, arrValue[1] * noise._positionAmplitude._y, arrValue[2] * noise._positionAmplitude._z };
        offset._rotation = float3{ arrValue[3] * noise._rotationAmplitude.getPitch().radians(), arrValue[4] * noise._rotationAmplitude.getYaw().radians(),
                                   arrValue[5] * noise._rotationAmplitude.getRoll().radians() };
        return offset;
    }

    CameraTarget CameraTarget::makeGroup( const float3* pPoint, uint32 pointCount )
    {
        CameraTarget target;
        if ( pPoint == nullptr || pointCount == 0 )
            return target;
        float3 boundsMin = pPoint[0];
        float3 boundsMax = pPoint[0];
        for ( uint32 index = 1; index < pointCount; ++index )
        {
            boundsMin = float3::min( boundsMin, pPoint[index] );
            boundsMax = float3::max( boundsMax, pPoint[index] );
        }
        target._focus = ( boundsMin + boundsMax ) * 0.5f;
        for ( uint32 index = 0; index < pointCount; ++index )
        {
            target._groupRadius = MathUtil::max( target._groupRadius, ( pPoint[index] - target._focus ).getLength() );
        }
        return target;
    }

    CameraPresetCatalog::CameraPresetCatalog()
        : _listBlendRule{}
        , _listContext{}
        , _defaultBlend{}
    {
    }

    void CameraPresetCatalog::clear()
    {
        GameCatalog<CameraPresetDef, XMLCatalog<CameraPresetCatalog>>::clear();
        _listBlendRule.clear();
        _listContext.clear();
        _defaultBlend = BlendCurveDef{};
    }

    const CameraPresetCatalog::ContextDef* CameraPresetCatalog::findContext( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&ContextDef::_name>( _listContext, name );
    }

    hashed_string CameraPresetCatalog::resolveContextPreset( const hashed_string& selected, const vector<hashed_string>& listActive ) const
    {
        if ( _listContext.empty() || listActive.empty() ) // 프레임마다 불린다 — 켜진 상황이 없으면 고를 것이 없다
            return selected;
        static const hashed_string s_any( CameraPresetCatalogInternal::kAnyPreset );
        const ContextDef*          pWinner = nullptr;
        const hashed_string*       pTo     = nullptr;
        for ( const ContextDef& context : _listContext )
        {
            const bool bLowerPriority = pWinner != nullptr && context._priority <= pWinner->_priority;
            if ( bLowerPriority || VectorUtil::contains( listActive, context._name ) == false )
                continue;
            const CameraContextMap* pMap = VectorUtil::findIf( context._listMap, [&]( const CameraContextMap& map )
            { return map._from == selected || map._from == s_any; } );
            if ( pMap == nullptr )
                continue;
            pWinner = &context;
            pTo     = &pMap->_to;
        }
        return pTo != nullptr ? *pTo : selected;
    }

    bool CameraPresetCatalog::isContextPreset( const hashed_string& id ) const
    {
        return ContainerUtil::containsIf( _listContext, [&id]( const ContextDef& context )
        { return VectorUtil::containsBy<&CameraContextMap::_to>( context._listMap, id ); } );
    }

    const BlendCurveDef& CameraPresetCatalog::getBlend( const hashed_string& from, const hashed_string& to ) const
    {
        static const hashed_string s_any( CameraPresetCatalogInternal::kAnyPreset );
        const BlendCurveDef*       pFromAny = nullptr;
        const BlendCurveDef*       pToAny   = nullptr;
        for ( const BlendRule& rule : _listBlendRule )
        {
            const bool bFromMatches = rule._from == from;
            const bool bToMatches   = rule._to == to;
            if ( bFromMatches && bToMatches )
                return rule._blend;
            const bool bFromAnyMatch = pFromAny == nullptr && rule._from == s_any && bToMatches;
            if ( bFromAnyMatch )
                pFromAny = &rule._blend;
            const bool bToAnyMatch = pToAny == nullptr && bFromMatches && rule._to == s_any;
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

    XMLElementReadResult CameraPresetCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        /** 프리셋의 섹션 표가 루트의 원문으로 줄을 세도록 원문을 든 읽는 쪽을 둔다. 함수 안의 형식이라 비공개 읽기를 부를 수 있다. */
        struct RootReader
        {
            CameraPresetCatalog& _catalog;
            const XMLSourceText& _source;

            bool loadDefaultBlend( const XMLNode& node, ValidationContext& readContext ) { return _catalog.loadDefaultBlend( node, readContext ); }
            bool loadPreset( const XMLNode& node, ValidationContext& readContext ) { return _catalog.loadPreset( node, _source, readContext ); }
            bool loadBlendRule( const XMLNode& node, ValidationContext& readContext ) { return _catalog.loadBlendRule( node, readContext ); }
            bool loadContext( const XMLNode& node, ValidationContext& readContext ) { return _catalog.loadContext( node, readContext ); }
        };
        // 기본 블렌드를 먼저 — `<BlendIn>` 이 없는 프리셋이 이 값으로 시작한다.
        using Element                          = XMLCatalogElement<RootReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RootReader::loadDefaultBlend>( "DefaultBlend" ).uncounted(),
            Element::of<&RootReader::loadPreset>( CameraPresetCatalog::kPresetElement ),
            Element::of<&RootReader::loadBlendRule>( "Blend" ).uncounted(),
            Element::of<&RootReader::loadContext>( "Context" ).uncounted(),
        };
        RootReader                 reader{ *this, root.getSource() };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( reader, root, context, kArrElement );
        return validateContextList( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool CameraPresetCatalog::loadDefaultBlend( const XMLNode& node, ValidationContext& context )
    {
        if ( CameraPresetCatalogInternal::readBlend( node, _defaultBlend, context ) )
            return true;
        context.addError( "CameraPreset.DefaultBlendInvalidParams", "<DefaultBlend> has invalid fields" );
        return false;
    }

    bool CameraPresetCatalog::loadPreset( const XMLNode& node, const XMLSourceText& source, ValidationContext& context )
    {
        auto [head, bHeadRead] = XMLFields::readProperties<CameraPresetHeadParams>( node, context, nullptr, &XMLFields::isChildReadByCaller );
        if ( bHeadRead == false )
            return false;
        const utf8* const pID = head._id.c_str();
        CameraPresetDef   def;
        def._id      = head._id;
        def._blendIn = _defaultBlend;
        if ( CameraPresetCatalogInternal::readPreset( node, source, def, context ) == false )
        {
            // 틀린 값으로 반쯤 읽은 프리셋을 쓰지 않는다 — 켜려는 쪽이 없는 id 로 알게 된다.
            context.addError( "CameraPreset.PresetInvalidFieldsSkipped", "preset '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( def, context, *this );
    }

    bool CameraPresetCatalog::loadBlendRule( const XMLNode& node, ValidationContext& context )
    {
        CameraBlendRuleParams row;
        static_cast<BlendCurveDef&>( row ) = _defaultBlend;
        const bool bRowRead                = CameraPresetCatalogInternal::readBlend( node, row, context );
        if ( row._from.empty() || row._to.empty() )
        {
            context.addError( "CameraPreset.BlendNeedsBothSkipped", "<Blend> needs both from and to - skipped" );
            return false;
        }
        const bool bRepeated = ContainerUtil::containsIf( _listBlendRule, [&row]( const BlendRule& other )
        { return other._from == row._from && other._to == row._to; } );
        if ( bRepeated )
        {
            context.addError( "CameraPreset.BlendDefinedTwice", "<Blend from=\"%#\" to=\"%#\"> is defined twice - skipped", row._from.c_str(), row._to.c_str() );
            return false;
        }
        BlendRule rule;
        rule._from  = row._from;
        rule._to    = row._to;
        rule._blend = static_cast<const BlendCurveDef&>( row );
        if ( bRowRead == false )
        {
            context.addError( "CameraPreset.BlendInvalidFieldsSkipped", "<Blend from=\"%#\" to=\"%#\"> has invalid fields - skipped", row._from.c_str(), row._to.c_str() );
            return false;
        }
        _listBlendRule.push_back( rule );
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
        if ( head._listMap.empty() )
        {
            issues.addError( "CameraPreset.ContextNeedsMaps", "context '%#' needs one or more <Map from to> - skipped", head._name.c_str() );
            return false;
        }
        ContextDef context;
        context._name     = head._name;
        context._action   = head._action;
        context._priority = head._priority;
        context._listMap  = std::move( head._listMap );
        _listContext.push_back( std::move( context ) );
        return true;
    }

    bool CameraPresetCatalog::validateContextList( ValidationContext& issues ) const
    {
        const hashed_string any( CameraPresetCatalogInternal::kAnyPreset );
        bool                bValid = true;
        for ( const ContextDef& context : _listContext )
        {
            for ( const CameraContextMap& map : context._listMap )
            {
                const bool bFromKnown = map._from == any || find( map._from ) != nullptr;
                if ( bFromKnown && find( map._to ) != nullptr )
                    continue;
                issues.addError( "CameraPreset.ContextUnknownPreset", "context '%#' maps '%#' -> '%#', which is not a preset here", context._name.c_str(), map._from.c_str(), map._to.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    /** @brief `CameraPresetCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( CameraPresets, CameraPresetCatalog, SW_GAME_API, CameraPresetCatalog::kAssetType.withLoader( AssetTypeLoader::of<CameraPresetCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "CameraPresetCatalog.cpp.gen.inl"
