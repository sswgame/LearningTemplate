#include "pch.h"

#include "Engine/VFX/VFXEffectDef.h"

#include "Core/Log/Logger.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 커브 키 시각이 수명 비율 0..1 안인 한계입니다. */
        struct VFXEffectDefInternal
        {
            static constexpr float32 kLifeRatioMin = 0.0f;
            static constexpr float32 kLifeRatioMax = 1.0f;

            /** @brief 효과 파일을 읽는 로더 모양입니다(데이터 종류 표가 부릅니다). */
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

            /**
             * @brief 모듈 표의 한 줄 — 방출기 칸 하나가 돌 수 있는 곳과 수명에 하는 일입니다.
             * @details 칸마다 한 줄이다(이름은 리플렉션 칸 이름). 값으로 대상이 달라지는 모듈(충돌 · 라이트 · 메시)은 모듈 구조체가 스스로 답한다
             *          (`getSupportedTargets`). 표에 없는 칸은 테스트가 막는다 — 새 모듈이 대상을 선언하지 않고 GPU 로 가는 길이 없다.
             */
            struct ModuleRow
            {
                const utf8* _pFieldName;
                VFXSimulationTargetSet ( *_pComputeTargets )( const VFXEmitterDef& def );
                bool _bMayExtendLifetime; ///< 입자 수명을 `_lifetimeMax` 보다 늘릴 수 있다(지금은 없다 — 생기면 GPU 방출기의 "끝났다" 를 다시 정해야 한다)
            };

            static VFXSimulationTargetSet everyTarget( const VFXEmitterDef& /*def*/ ) { return VFXSimulationTargetSet::makeAll(); }
            static VFXSimulationTargetSet meshTargets( const VFXEmitterDef& def )
            {
                return def._renderMode == VFXRenderMode::Mesh ? def._mesh.getSupportedTargets() : VFXSimulationTargetSet::makeAll();
            }
            static VFXSimulationTargetSet collisionTargets( const VFXEmitterDef& def ) { return def._collision.getSupportedTargets(); }
            static VFXSimulationTargetSet lightTargets( const VFXEmitterDef& def ) { return def._light.getSupportedTargets(); }
            static VFXSimulationTargetSet shapeTargets( const VFXEmitterDef& def ) { return def._shape.getSupportedTargets(); }
            static VFXSimulationTargetSet forceTargets( const VFXEmitterDef& def ) { return def._force.getSupportedTargets(); }
            static VFXSimulationTargetSet rotationTargets( const VFXEmitterDef& def ) { return def._rotation.getSupportedTargets(); }

            /// @brief 격자 해시의 좌표 · 채널 곱수와 lowbias32 섞기 곱수입니다(vfx_simulate.hlsl `hashLatticeValue` 와 같은 값).
            static constexpr uint32 kHashMultiplierX       = 0x8DA6B343u;
            static constexpr uint32 kHashMultiplierY       = 0xD8163841u;
            static constexpr uint32 kHashMultiplierZ       = 0xCB1AB31Fu;
            static constexpr uint32 kHashMultiplierChannel = 0x165667B1u;
            static constexpr uint32 kHashMix0              = 0x7FEB352Du;
            static constexpr uint32 kHashMix1              = 0x846CA68Bu;
            /// @brief 해시의 위 24 비트를 [-1, 1) 로 펴는 배율입니다(float 에 정확히 담기는 비트 수).
            static constexpr float32 kHashToSignedUnit = 2.0f / 16777216.0f;
            /// @brief 부피가 고르게 차는 거리 비율의 차원입니다 — 원판은 넓이(2), 구 · 원뿔은 부피(3).
            static constexpr float32 kCircleDimension = 2.0f;
            static constexpr float32 kVolumeDimension = 3.0f;

            /// @brief 3 차 smoothstep 3t² - 2t³ 의 계수입니다. 기울기는 6t(1 - t) = 두 계수의 곱 × t(1 - t) 다.
            static constexpr float32 kFadeSquareCoefficient = 3.0f;
            static constexpr float32 kFadeCubeCoefficient   = 2.0f;

            /** @brief smoothstep 의 값과 기울기입니다(값 노이즈의 칸 안 보간). */
            static float32 computeFade( float32 ratio ) { return ratio * ratio * ( kFadeSquareCoefficient - kFadeCubeCoefficient * ratio ); }
            static float32 computeFadeSlope( float32 ratio ) { return kFadeSquareCoefficient * kFadeCubeCoefficient * ratio * ( 1.0f - ratio ); }

            /** @brief 해시 격자 값 노이즈의 기울기입니다(값 노이즈의 해석 미분, vfx_simulate.hlsl `sampleNoiseGradient` 와 같은 식). */
            static float3 sampleNoiseGradient( const float3& position, uint32 channel )
            {
                const float32 floorX = MathUtil::floor( position._x );
                const float32 floorY = MathUtil::floor( position._y );
                const float32 floorZ = MathUtil::floor( position._z );
                const int32   cellX  = static_cast<int32>( floorX );
                const int32   cellY  = static_cast<int32>( floorY );
                const int32   cellZ  = static_cast<int32>( floorZ );
                const float32 fadeX  = computeFade( position._x - floorX );
                const float32 fadeY  = computeFade( position._y - floorY );
                const float32 fadeZ  = computeFade( position._z - floorZ );
                // 모서리 여덟(이름의 숫자는 x · y · z 쪽으로 한 칸 옮겼는지)과 삼선형 보간의 항.
                const float32 corner000 = VFXForceDef::hashLatticeValue( cellX, cellY, cellZ, channel );
                const float32 corner100 = VFXForceDef::hashLatticeValue( cellX + 1, cellY, cellZ, channel );
                const float32 corner010 = VFXForceDef::hashLatticeValue( cellX, cellY + 1, cellZ, channel );
                const float32 corner110 = VFXForceDef::hashLatticeValue( cellX + 1, cellY + 1, cellZ, channel );
                const float32 corner001 = VFXForceDef::hashLatticeValue( cellX, cellY, cellZ + 1, channel );
                const float32 corner101 = VFXForceDef::hashLatticeValue( cellX + 1, cellY, cellZ + 1, channel );
                const float32 corner011 = VFXForceDef::hashLatticeValue( cellX, cellY + 1, cellZ + 1, channel );
                const float32 corner111 = VFXForceDef::hashLatticeValue( cellX + 1, cellY + 1, cellZ + 1, channel );
                const float32 termX     = corner100 - corner000;
                const float32 termY     = corner010 - corner000;
                const float32 termZ     = corner001 - corner000;
                const float32 termXY    = corner000 - corner100 - corner010 + corner110;
                const float32 termYZ    = corner000 - corner010 - corner001 + corner011;
                const float32 termXZ    = corner000 - corner100 - corner001 + corner101;
                const float32 termXYZ   = -corner000 + corner100 + corner010 - corner110 + corner001 - corner101 - corner011 + corner111;
                return float3{ computeFadeSlope( position._x - floorX ) * ( termX + termXY * fadeY + termXZ * fadeZ + termXYZ * fadeY * fadeZ ),
                               computeFadeSlope( position._y - floorY ) * ( termY + termYZ * fadeZ + termXY * fadeX + termXYZ * fadeZ * fadeX ),
                               computeFadeSlope( position._z - floorZ ) * ( termZ + termXZ * fadeX + termYZ * fadeY + termXYZ * fadeX * fadeY ) };
            }

            /** @brief 안쪽 비율 @p inner(0 ~ 1)부터 바깥까지 부피가 고르게 차는 거리 비율입니다(@p power 는 차원, 원판 2 · 구 3). */
            static float32 computeRadiusRatio( float32 inner, float32 unit, float32 power )
            {
                const float32 innerPower = MathUtil::pow( inner, power );
                return MathUtil::pow( MathUtil::lerpDelta( innerPower, 1.0f, unit ), 1.0f / power );
            }

            /** @brief 방출기의 모든 칸입니다. 칸을 더하면 여기에 줄을 더한다(`VFXEffectDefTest.EveryEmitterFieldDeclaresItsTargets`). */
            static constexpr ModuleRow kArrModuleRow[] = {
                {         "_name",      &everyTarget, false},
                {   "_renderMode",      &everyTarget, false},
                {  "_texturePath",      &everyTarget, false},
                {    "_blendMode",      &everyTarget, false},
                {     "_sortMode",      &everyTarget, false},
                {       "_sprite",      &everyTarget, false},
                {         "_mesh",      &meshTargets, false},
                {     "_bLooping",      &everyTarget, false},
                { "_maxParticles",      &everyTarget, false},
                {     "_duration",      &everyTarget, false},
                {    "_spawnRate",      &everyTarget, false},
                {    "_listBurst",      &everyTarget, false},
                {  "_lifetimeMin",      &everyTarget, false},
                {  "_lifetimeMax",      &everyTarget, false},
                {        "_shape",     &shapeTargets, false},
                {        "_space",      &everyTarget, false},
                {  "_velocityMin",      &everyTarget, false},
                {  "_velocityMax",      &everyTarget, false},
                {      "_gravity",      &everyTarget, false},
                {        "_force",     &forceTargets, false},
                {     "_rotation",  &rotationTargets, false},
                { "_sizeOverLife",      &everyTarget, false},
                {"_colorOverLife",      &everyTarget, false},
                {    "_collision", &collisionTargets, false},
                {        "_light",     &lightTargets, false},
                {"_tintParameter",      &everyTarget, false},
                {"_sizeParameter",      &everyTarget, false},
            };
        };
    } // namespace

    /**
     * 효과 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). 접미사 글자는 에셋 종류와 같은 `kExtension` 하나다.
     * 시뮬레이션이 방출기 정의를 별칭 포인터로 쥐므로 다시 읽기는 떼어 낸다(`Detach`).
     */
    SW_SHARED_ASSET_CACHE( VFXEffectDef, VFXEffectDef,
                           VFXEffectDef::kAssetType.withPathRule( AssetPathRule{ {}, {}, VFXEffectDef::kExtension } ).withLoader( AssetTypeLoader::of<VFXEffectDef>( MemoryTag::Asset ) ) );
} // namespace sw

namespace sw
{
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

    VFXSimulationTargetSet VFXCollisionDef::getSupportedTargets() const
    {
        if ( _mode == VFXCollisionMode::None )
            return VFXSimulationTargetSet::makeAll();
        switch ( _method )
        {
            case VFXCollisionMethod::PhysicsRaycast:
                return VFXSimulationTargetSet::makeOnly( ProcessorKind::CPU );
            case VFXCollisionMethod::SceneDepth:
            case VFXCollisionMethod::RainOcclusion:
                return VFXSimulationTargetSet::makeOnly( ProcessorKind::GPU );
        }
        return VFXSimulationTargetSet{}; // 읽기가 모르는 값을 거절한다 — 여기 오면 빈 집합이라 검증이 막는다
    }

    float3 VFXSpawnShapeDef::computeOffset( float32 u0, float32 u1, float32 u2, float3& outDirection ) const
    {
        const float32 inner = 1.0f - _radiusThickness;
        switch ( _type )
        {
            case VFXSpawnShape::Box:
            {
                const float3 offset{ MathUtil::lerpDelta( -_halfExtents._x, _halfExtents._x, u0 ), MathUtil::lerpDelta( -_halfExtents._y, _halfExtents._y, u1 ),
                                     MathUtil::lerpDelta( -_halfExtents._z, _halfExtents._z, u2 ) };
                outDirection = offset.normalize();
                return offset;
            }
            case VFXSpawnShape::Sphere:
            {
                const float32 height = 1.0f - ( u0 + u0 );
                const float32 ring   = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f - height * height ) );
                const float32 angle  = MathUtil::kTwoPi * u1;
                outDirection         = float3{ ring * MathUtil::cos( angle ), height, ring * MathUtil::sin( angle ) };
                return outDirection * ( _radius * VFXEffectDefInternal::computeRadiusRatio( inner, u2, VFXEffectDefInternal::kVolumeDimension ) );
            }
            case VFXSpawnShape::Cone:
            {
                // 겉넓이가 고르게 차도록 축과의 각의 코사인을 고르게 뽑는다(구 띠의 넓이는 코사인에 비례한다).
                const float32 cosine = MathUtil::lerpDelta( 1.0f, MathUtil::cos( _coneAngle ), u0 );
                const float32 sine   = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f - cosine * cosine ) );
                const float32 angle  = MathUtil::kTwoPi * u1;
                outDirection         = float3{ sine * MathUtil::cos( angle ), cosine, sine * MathUtil::sin( angle ) };
                return outDirection * ( _radius * VFXEffectDefInternal::computeRadiusRatio( inner, u2, VFXEffectDefInternal::kVolumeDimension ) );
            }
            case VFXSpawnShape::Circle:
            {
                const float32 angle = MathUtil::kTwoPi * u0;
                outDirection        = float3{ MathUtil::cos( angle ), 0.0f, MathUtil::sin( angle ) };
                return outDirection * ( _radius * VFXEffectDefInternal::computeRadiusRatio( inner, u1, VFXEffectDefInternal::kCircleDimension ) );
            }
        }
        outDirection = float3::Zero; // 읽기가 모르는 값을 거절한다
        return float3::Zero;
    }

    float32 VFXForceDef::hashLatticeValue( int32 cellX, int32 cellY, int32 cellZ, uint32 channel )
    {
        // 좌표마다 큰 홀수를 곱해 섞고 lowbias32 로 비트를 흩는다. 부호 있는 칸을 그대로 비트로 쓰므로 음수 칸도 GPU 의 asuint 와 같다.
        using Internal = VFXEffectDefInternal;
        uint32 hash    = ( static_cast<uint32>( cellX ) * Internal::kHashMultiplierX ) ^ ( static_cast<uint32>( cellY ) * Internal::kHashMultiplierY ) ^
                      ( static_cast<uint32>( cellZ ) * Internal::kHashMultiplierZ ) ^ ( channel * Internal::kHashMultiplierChannel );
        hash ^= hash >> 16u;
        hash *= Internal::kHashMix0;
        hash ^= hash >> 15u;
        hash *= Internal::kHashMix1;
        hash ^= hash >> 16u;
        return static_cast<float32>( hash >> 8u ) * Internal::kHashToSignedUnit - 1.0f;
    }

    float3 VFXForceDef::computeTurbulence( const float3& position ) const
    {
        if ( _turbulenceStrength <= 0.0f )
            return float3::Zero;
        const float3 sample    = position * _turbulenceFrequency;
        const float3 gradient0 = VFXEffectDefInternal::sampleNoiseGradient( sample, 0u );
        const float3 gradient1 = VFXEffectDefInternal::sampleNoiseGradient( sample, 1u );
        const float3 gradient2 = VFXEffectDefInternal::sampleNoiseGradient( sample, 2u );
        // 퍼텐셜 (N0, N1, N2) 의 컬.
        const float3 curl{ gradient2._y - gradient1._z, gradient0._z - gradient2._x, gradient1._x - gradient0._y };
        return curl * _turbulenceStrength;
    }

    VFXSimulationTargetSet VFXEmitterDef::computeSupportedTargets() const
    {
        VFXSimulationTargetSet supported = VFXSimulationTargetSet::makeAll();
        for ( const VFXEffectDefInternal::ModuleRow& row : VFXEffectDefInternal::kArrModuleRow )
        {
            supported = supported.intersect( row._pComputeTargets( *this ) );
        }
        return supported;
    }

    const utf8* VFXEmitterDef::findModuleExcluding( ProcessorKind target ) const
    {
        for ( const VFXEffectDefInternal::ModuleRow& row : VFXEffectDefInternal::kArrModuleRow )
        {
            if ( row._pComputeTargets( *this ).has( target ) == false )
                return row._pFieldName;
        }
        return nullptr;
    }

    bool VFXEmitterDef::isLifetimeBoundedByMax() const
    {
        for ( const VFXEffectDefInternal::ModuleRow& row : VFXEffectDefInternal::kArrModuleRow )
        {
            if ( row._bMayExtendLifetime )
                return false;
        }
        return true;
    }

    bool VFXEmitterDef::hasModuleRow( string_view fieldName )
    {
        for ( const VFXEffectDefInternal::ModuleRow& row : VFXEffectDefInternal::kArrModuleRow )
        {
            if ( fieldName == row._pFieldName )
                return true;
        }
        return false;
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
            // GPU 정렬은 정렬 모드와 상관없이 워크그룹 하나의 바이토닉 정렬(vfx_particle_sort.hlsl)이다 — 나이 순서도 같은 한도가 걸린다(RN-15 결정 5 를 나이 순서까지 넓혔다).
            // 넘으면 정렬을 건너뛰지 않고 로드를 멈춘다(CPU 정렬은 한도가 없다).
            const bool bGPUSorted = computeSupportedTargets().has( ProcessorKind::GPU );
            if ( bGPUSorted )
                Check::expect( _maxParticles <= kMaxGPUSortedParticles, context, _name, "_sortMode on a GPU emitter sorts at most 512 particles - lower _maxParticles or use a CPU-only module" );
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
        Check::expect( _duration > 0.0f, context, _name, "_duration must be above 0" );
        Check::expect( _lifetimeMin > 0.0f, context, _name, "_lifetimeMin must be above 0" );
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

        const bool bVelocityOrdered = _velocityMin._x <= _velocityMax._x && _velocityMin._y <= _velocityMax._y && _velocityMin._z <= _velocityMax._z;
        Check::expect( bVelocityOrdered, context, _name, "_velocityMax must not be below _velocityMin on any axis" );

        for ( const VFXBurstDef& burst : _listBurst )
        {
            Check::expect( burst._count >= 1, context, _name, "a burst needs _count of 1 or more" );
            Check::expect( burst._time <= _duration, context, _name, "a burst _time must be inside _duration" );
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
        if ( _collision._openSkyDistance > 0.0f )
        {
            const bool bRaycast = _collision._mode != VFXCollisionMode::None && _collision._method == VFXCollisionMethod::PhysicsRaycast;
            Check::expect( bRaycast, context, _name, "_collision._openSkyDistance needs the PhysicsRaycast collision method" );
        }
        // 시뮬레이션 대상은 모듈 대상의 교집합이다. 비면 어느 곳에서도 돌 수 없다 — 한쪽 모듈을 조용히 끄지 않고 로드를 멈춘다.
        if ( computeSupportedTargets().isEmpty() )
        {
            context.addError( "VFX.NoSimulationTargetForEmitter", "emitter '%#' uses %# (no CPU simulation) and %# (no GPU simulation) - no simulation target runs both", _name, findModuleExcluding( ProcessorKind::CPU ), findModuleExcluding( ProcessorKind::GPU ) );
        }
    }
} // namespace sw

namespace sw
{
    shared_ptr<const VFXEffectDef> VFXEffectDef::makeFromXMLText( string_view xmlText, string_view sourceLabel )
    {
        const shared_ptr<VFXEffectDef> pEffect = make_shared<VFXEffectDef>();
        return pEffect->loadFromDetachedText( xmlText, sourceLabel ) ? pEffect : nullptr;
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
            // 시뮬레이션 대상은 데이터가 정한다 — 한 곳에서만 도는 방출기는 그 까닭(모듈 칸)을 남긴다(둘 다 되면 `VFXComponent` 가 고른다).
            const VFXSimulationTargetSet supported = emitter.computeSupportedTargets();
            if ( supported.has( ProcessorKind::GPU ) == false )
                SW_LOG_INFO_ID( "VFXEffectDef.VFXEmitterUsesSimulates", "VFX '%#': emitter '%#' uses %# - it simulates on the CPU in every build", sourceLabel, emitter._name, emitter.findModuleExcluding( ProcessorKind::GPU ) );
            if ( supported.has( ProcessorKind::CPU ) == false )
                SW_LOG_INFO_ID( "VFXEffectDef.VFXEmitterUsesSimulates2", "VFX '%#': emitter '%#' uses %# - it simulates on the GPU in every build", sourceLabel, emitter._name, emitter.findModuleExcluding( ProcessorKind::CPU ) );
            // 풀이 찰 수 있는 데이터는 읽을 때 알린다 — 일정만으로 정해지는 상한(생성률 × 가장 긴 수명 + 버스트 전부)이다. CPU 는 차는 순간에도 경고하고,
            // GPU 는 버린 수를 간접 인자 버퍼에 센다(SW_VFX_ARGS_WORD_DROPPED — 읽어 오는 길은 아직 없다).
            float32 worstAlive = emitter._spawnRate * emitter._lifetimeMax;
            for ( const VFXBurstDef& burst : emitter._listBurst )
            {
                worstAlive += static_cast<float32>( burst._count );
            }
            if ( worstAlive > static_cast<float32>( emitter._maxParticles ) )
                SW_LOG_WARNING_ID( "VFXEffectDef.VFXEmitterMayNeed", "VFX '%#': emitter '%#' may need %# particles but its pool holds %# - new particles are dropped while it is full", sourceLabel,
                                   emitter._name, worstAlive, emitter._maxParticles );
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
        for ( size_t emitterIndex = 0; emitterIndex < _listEmitter.size(); ++emitterIndex )
        {
            _listEmitter[emitterIndex].validate( context );
            for ( size_t otherIndex = 0; otherIndex < emitterIndex; ++otherIndex )
            {
                if ( _listEmitter[otherIndex]._name == _listEmitter[emitterIndex]._name )
                {
                    context.addError( "VFXEffectDef.VFXEmitterNameUsed", "emitter name '%#' is used twice", _listEmitter[emitterIndex]._name );
                }
            }
            // 묶음이 없는 이름을 가리키면 조용히 1 배로 그리지 않고 로드를 멈춘다 — 변형이 부모의 파라미터를 지워도 여기서 드러난다.
            const VFXEmitterDef& emitter = _listEmitter[emitterIndex];
            if ( emitter._tintParameter.empty() == false && findUserParameter( emitter._tintParameter ) == nullptr )
            {
                context.addError( "VFXEffectDef.VFXEmitterUnknownUserParameter", "emitter '%#' binds unknown user parameter '%#'", emitter._name, emitter._tintParameter );
            }
            if ( emitter._sizeParameter.empty() == false && findUserParameter( emitter._sizeParameter ) == nullptr )
            {
                context.addError( "VFXEffectDef.VFXEmitterUnknownUserParameter", "emitter '%#' binds unknown user parameter '%#'", emitter._name, emitter._sizeParameter );
            }
        }
        for ( size_t parameterIndex = 0; parameterIndex < _listUserParameter.size(); ++parameterIndex )
        {
            const string& name      = _listUserParameter[parameterIndex]._name;
            bool          bRepeated = name.empty();
            for ( size_t otherIndex = 0; otherIndex < parameterIndex; ++otherIndex )
            {
                bRepeated = bRepeated || _listUserParameter[otherIndex]._name == name;
            }
            if ( bRepeated )
            {
                context.addError( "VFXEffectDef.VFXUserParameterName", "user parameter %# has an empty or repeated name '%#'", parameterIndex, name );
            }
        }
    }

    const VFXUserParameterDef* VFXEffectDef::findUserParameter( string_view name ) const
    {
        for ( const VFXUserParameterDef& parameter : _listUserParameter )
        {
            if ( string_view( parameter._name ) == name )
                return &parameter;
        }
        return nullptr;
    }
} // namespace sw

namespace sw
{
} // namespace sw
