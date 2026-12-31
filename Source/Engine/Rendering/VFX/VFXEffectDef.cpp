#include "pch.h"

#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 커브 키 시각이 수명 비율 0..1 안인 한계입니다. */
        struct VFXEffectDefInternal
        {
            static constexpr float32 kLifeRatioMin = 0.0f;
            static constexpr float32 kLifeRatioMax = 1.0f;

            /** @brief 필수 커브입니다. 키가 하나도 없거나 키 시각이 0..1 밖이면 오류를 적습니다. */
            static void validateRequiredCurve( const FloatCurve& curve, ValidationContext& context, string_view emitterName, const utf8* pCurveName )
            {
                if ( curve._listKey.empty() )
                {
                    context.addError( "VFXEffectDef.VFXEmitterNeedsKeys", "emitter '%#' needs keys in %#", emitterName, pCurveName );
                    return;
                }
                for ( const FloatCurveKey& key : curve._listKey )
                {
                    const bool bInRange = kLifeRatioMin <= key._time && key._time <= kLifeRatioMax;
                    if ( bInRange == false )
                        context.addError( "VFXEffectDef.VFXEmitterKeyTime", "emitter '%#' %# key time %# is outside the life ratio 0..1", emitterName, pCurveName, key._time );
                }
            }

            /** @brief 칸 하나의 조건이 거짓이면 오류를 적습니다. */
            static void expect( bool bCondition, ValidationContext& context, string_view emitterName, const utf8* pMessage )
            {
                if ( bCondition == false )
                    context.addError( "VFXEffectDef.VFXEmitter", "emitter '%#' %#", emitterName, pMessage );
            }
        };
    } // namespace

    /**
     * 효과 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). 접미사 글자는 에셋 종류와 같은 `kExtension` 하나다.
     * 시뮬레이션이 방출기 정의를 별칭 포인터로 쥐므로 다시 읽기는 떼어 낸다(`Detach`).
     */
    SW_SHARED_ASSET_CACHE( VFXEffectDef, VFXEffectDef, VFXEffectDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<VFXEffectDef>( MemoryTag::Asset ) ) );

    VFXMeshRenderDef::VFXMeshRenderDef() = default;

    VFXEmitterDef::VFXEmitterDef() = default;

    bool VFXSpriteDef::isDefault() const
    {
        return _alignment == VFXSpriteAlignment::FaceCamera && _velocityStretch == 0.0f && _subImageColumns == 1u && _subImageRows == 1u && _bSubImageBlend == false &&
               _softFadeDistance == 0.0f;
    }

    void VFXEmitterDef::sortCurves()
    {
        _sizeOverLife.sortAndComputeAutoTangents();
        _colorOverLife._red.sortAndComputeAutoTangents();
        _colorOverLife._green.sortAndComputeAutoTangents();
        _colorOverLife._blue.sortAndComputeAutoTangents();
        _colorOverLife._alpha.sortAndComputeAutoTangents();
    }

    void VFXEmitterDef::validate( ValidationContext& context ) const
    {
        using Check = VFXEffectDefInternal;

        Check::expect( _name.empty() == false, context, _name, "_name is required" );
        // 모양마다 쓰는 칸이 다르다. 쓰지 않는 칸에 값이 있으면 데이터가 뜻한 것과 다르게 그려지므로 오류다.
        if ( _renderMode == VFXRenderMode::Mesh )
        {
            Check::expect( _mesh._meshID.empty() == false, context, _name, "_mesh._meshID is required for the Mesh render mode" );
            Check::expect( _texturePath.empty(), context, _name, "_texturePath must be empty for the Mesh render mode (the material draws it)" );
        }
        else
        {
            Check::expect( _texturePath.empty() == false, context, _name, "_texturePath is required" );
            const bool bNoMesh = _mesh._meshID.empty() && _mesh._materialPath.empty();
            Check::expect( bNoMesh, context, _name, "_mesh is only for the Mesh render mode" );
        }
        // 정렬은 알파 블렌드 빌보드만 뜻이 있다 — 더하기는 순서와 무관하고, 띠는 태어난 순서가 모양이며, 메시는 머티리얼이 그린다. 뜻 없는 값은 조용히 무시하지 않고 로드를 멈춘다.
        if ( _sortMode != VFXSortMode::None )
        {
            Check::expect( _blendMode == VFXBlendMode::Alpha, context, _name, "_sortMode needs the Alpha blend mode (Additive does not depend on draw order)" );
            Check::expect( _renderMode == VFXRenderMode::Billboard, context, _name, "_sortMode is only for the Billboard render mode (a ribbon's shape is its birth order)" );
            // 정렬은 모드와 상관없이 워크그룹 하나의 바이토닉 정렬(vfx_particle_sort.hlsl)이다 — 나이 순서도 같은 한도가 걸린다. 넘으면 정렬을 건너뛰지 않고 로드를 멈춘다.
            if ( _maxParticles > kMaxGPUSortedParticles )
                context.addError( "VFXEffectDef.VFXEmitter", "emitter '%#' _sortMode sorts at most %# particles - lower _maxParticles", _name, kMaxGPUSortedParticles );
        }
        // 빌보드 그리기 값은 빌보드만 읽는다. 띠 · 메시에 적힌 값은 그려지지 않으므로 로드를 멈춘다(정렬 칸과 같은 규칙).
        Check::expect( _renderMode == VFXRenderMode::Billboard || _sprite.isDefault(), context, _name, "_sprite is only for the Billboard render mode" );
        Check::expect( _sprite._alignment == VFXSpriteAlignment::VelocityStretch || _sprite._velocityStretch == 0.0f, context, _name,
                       "_sprite._velocityStretch is only for the VelocityStretch alignment" );
        Check::expect( _sprite._subImageColumns >= 1u && _sprite._subImageRows >= 1u, context, _name, "_sprite._subImageColumns and _subImageRows must be 1 or more" );
        Check::expect( _sprite._bSubImageBlend == false || _sprite._subImageColumns * _sprite._subImageRows > 1u, context, _name,
                       "_sprite._bSubImageBlend needs a flipbook of 2 or more frames" );
        const uint32 minParticles = _renderMode == VFXRenderMode::Ribbon ? 2u : 1u;
        Check::expect( _maxParticles >= minParticles, context, _name, "_maxParticles must be 1 or more (2 or more for a ribbon)" );
        if ( _light._maxLights > 0 )
        {
            Check::expect( _light._radius > 0.0f, context, _name, "_light._radius must be above 0 when _light._maxLights is set" );
            Check::expect( _light._intensity > 0.0f, context, _name, "_light._intensity must be above 0 when _light._maxLights is set" );
        }
        Check::expect( _loopMode != LoopMode::PingPong, context, _name, "_loopMode must be Once or Loop (an emitter cannot run backwards)" );
        Check::expect( _duration > Duration::zero(), context, _name, "_duration must be above 0" );
        Check::expect( _lifetimeMin > Duration::zero(), context, _name, "_lifetimeMin must be above 0" );
        Check::expect( _lifetimeMin <= _lifetimeMax, context, _name, "_lifetimeMax must not be below _lifetimeMin" );
        const bool bEmits = _spawnRate > 0.0f || _listBurst.empty() == false;
        Check::expect( bEmits, context, _name, "needs _spawnRate above 0 or a burst" );

        // 모양마다 쓰는 칸이 다르다. 쓰지 않는 칸에 값이 있으면 데이터가 뜻한 모양이 아니므로 오류다(렌더 모양 칸과 같은 규칙).
        const bool bBox           = _shape._type == VFXSpawnShape::Box;
        const bool bCone          = _shape._type == VFXSpawnShape::Cone;
        const bool bSpawnBoxValid = _shape._halfExtents._x >= 0.0f && _shape._halfExtents._y >= 0.0f && _shape._halfExtents._z >= 0.0f;
        Check::expect( bSpawnBoxValid, context, _name, "_shape._halfExtents must not be negative on any axis" );
        Check::expect( bBox || _shape._halfExtents == float3::Zero, context, _name, "_shape._halfExtents is only for the Box shape" );
        Check::expect( bBox == false || _shape._radius == 0.0f, context, _name, "_shape._radius is not used by the Box shape" );
        Check::expect( bBox || _shape._radius > 0.0f, context, _name, "_shape._radius must be above 0 for the Sphere, Cone and Circle shapes" );
        Check::expect( bCone || _shape._coneAngle == 0.0f, context, _name, "_shape._coneAngle is only for the Cone shape" );
        Check::expect( bCone == false || _shape._coneAngle > 0.0f, context, _name, "_shape._coneAngle must be above 0 for the Cone shape" );
        const bool bRotationOrdered = _rotation._angleMin <= _rotation._angleMax && _rotation._angularVelocityMin <= _rotation._angularVelocityMax;
        Check::expect( bRotationOrdered, context, _name, "_rotation max values must not be below the min values" );
        Check::expect( _force._turbulenceStrength == 0.0f || _force._turbulenceFrequency > 0.0f, context, _name, "_force._turbulenceFrequency must be above 0 when _force._turbulenceStrength is set" );

        const bool bBoidsValid = _boids.isEnabled() == false || _boids._separationRadius <= _boids._neighborRadius;
        Check::expect( bBoidsValid, context, _name, "_boids needs _separationRadius within _neighborRadius" );
        if ( _boids.isEnabled() && _maxParticles > kMaxGPUBoidParticles )
            context.addError( "VFXEffectDef.VFXEmitter", "emitter '%#' _boids flocks at most %# particles - lower _maxParticles", _name, kMaxGPUBoidParticles );

        const bool bVelocityOrdered = _velocityMin._x <= _velocityMax._x && _velocityMin._y <= _velocityMax._y && _velocityMin._z <= _velocityMax._z;
        Check::expect( bVelocityOrdered, context, _name, "_velocityMax must not be below _velocityMin on any axis" );

        for ( const VFXBurstDef& burst : _listBurst )
        {
            Check::expect( burst._count >= 1, context, _name, "a burst needs _count of 1 or more" );
            Check::expect( burst._time <= _duration.toSecondsFloat32(), context, _name, "a burst _time must be inside _duration" );
        }

        Check::validateRequiredCurve( _sizeOverLife, context, _name, "_sizeOverLife" );
        Check::validateRequiredCurve( _colorOverLife._red, context, _name, "_colorOverLife._red" );
        Check::validateRequiredCurve( _colorOverLife._green, context, _name, "_colorOverLife._green" );
        Check::validateRequiredCurve( _colorOverLife._blue, context, _name, "_colorOverLife._blue" );
        Check::validateRequiredCurve( _colorOverLife._alpha, context, _name, "_colorOverLife._alpha" );

        const bool bSceneDepth = _collision._mode != VFXCollisionMode::None && _collision._method == VFXCollisionMethod::SceneDepth;
        if ( bSceneDepth )
            Check::expect( _collision._depthThickness > 0.0f, context, _name, "_collision._depthThickness must be above 0 for the SceneDepth method" );
        const bool bRainOcclusion = _collision._mode != VFXCollisionMode::None && _collision._method == VFXCollisionMethod::RainOcclusion;
        if ( bRainOcclusion )
            Check::expect( _collision._mode == VFXCollisionMode::Kill, context, _name, "the RainOcclusion method needs _collision._mode Kill (the map knows only that a point is covered)" );
    }

    bool VFXEffectDef::postLoad( string_view sourceLabel )
    {
        // 검사는 키 시각의 범위만 보므로 정렬이 검사 뒤에 와도 결과가 같다.
        for ( VFXEmitterDef& emitter : _listEmitter )
        {
            emitter.sortCurves();
        }
        for ( const VFXEmitterDef& emitter : _listEmitter )
        {
            // 풀이 찰 수 있는 데이터는 읽을 때 알린다 — 일정만으로 정해지는 상한(생성률 × 가장 긴 수명 + 버스트 전부)이다.
            // 실행 중에 버린 수는 간접 인자 버퍼에 있다(SW_VFX_ARGS_WORD_DROPPED — 읽어 오는 길은 아직 없다).
            float32 worstAlive = emitter._spawnRate * emitter._lifetimeMax.toSecondsFloat32();
            for ( const VFXBurstDef& burst : emitter._listBurst )
            {
                worstAlive += static_cast<float32>( burst._count );
            }
            if ( worstAlive > static_cast<float32>( emitter._maxParticles ) )
            {
                SW_LOG_WARNING_ID( "VFXEffectDef.VFXEmitterMayNeed", "VFX '%#': emitter '%#' may need %# particles but its pool holds %# - new particles are dropped while it is full", sourceLabel,
                                   emitter._name, worstAlive, emitter._maxParticles );
            }
        }
        return true;
    }

    void VFXEffectDef::validate( ValidationContext& context ) const
    {
        if ( _listEmitter.empty() )
        {
            context.addError( "VFXEffectDef.VFXNoEmittersListEmitter", "no emitters in <_listEmitter>" );
            return;
        }
        unordered_set<string_view> uniqueEmitterName; // 이름마다 목록을 찾으면 방출기 수의 제곱이다
        for ( const VFXEmitterDef& emitter : _listEmitter )
        {
            emitter.validate( context );
            if ( uniqueEmitterName.insert( string_view{ emitter._name } ).second == false )
                context.addError( "VFXEffectDef.VFXEmitterNameUsed", "emitter name '%#' is used twice", emitter._name );
            // 묶음이 없는 이름을 가리키면 조용히 1 배로 그리지 않고 로드를 멈춘다 — 변형이 부모의 파라미터를 지워도 여기서 드러난다.
            if ( emitter._tintParameter.empty() == false && findUserParameter( emitter._tintParameter ) == nullptr )
                context.addError( "VFXEffectDef.VFXEmitterUnknownUserParameter", "emitter '%#' binds unknown user parameter '%#'", emitter._name, emitter._tintParameter );
            if ( emitter._sizeParameter.empty() == false && findUserParameter( emitter._sizeParameter ) == nullptr )
                context.addError( "VFXEffectDef.VFXEmitterUnknownUserParameter", "emitter '%#' binds unknown user parameter '%#'", emitter._name, emitter._sizeParameter );
        }
        unordered_set<string_view> uniqueParameterName;
        for ( size_t parameterIndex = 0; parameterIndex < _listUserParameter.size(); ++parameterIndex )
        {
            const string& name      = _listUserParameter[parameterIndex]._name;
            const bool    bRepeated = uniqueParameterName.insert( string_view{ name } ).second == false;
            if ( name.empty() || bRepeated )
                context.addError( "VFXEffectDef.VFXUserParameterName", "user parameter %# has an empty or repeated name '%#'", parameterIndex, name );
        }
    }

    const VFXUserParameterDef* VFXEffectDef::findUserParameter( string_view name ) const
    {
        return VectorUtil::findIf( _listUserParameter, [name]( const VFXUserParameterDef& parameter )
        { return string_view( parameter._name ) == name; } );
    }
} // namespace sw
