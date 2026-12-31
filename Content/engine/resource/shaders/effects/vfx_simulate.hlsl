#define SW_RW_SLOT0_GL_FORMAT  "r32f" // 슬롯 0 은 R32F 깊이 히스토리다 — GL 은 묶은 포맷과 선언 포맷이 같아야 읽는다
#define SW_VFX_ARGS_READ_WRITE        // 간접 인자를 읽고 쓴다(vfx_args.hlsli)
#include "binding/binding.hlsli"
#include "effects/vfx_args.hlsli"
#include "shared/common/curve_math.hlsli"
#include "shared/effects/vfx_module_math.hlsli"
#include "shared/effects/vfx_simulate.hlsli"
#include "shared/lighting/light_data.hlsli"

/**
 * vfx_simulate.hlsl — 입자 시뮬레이션(컴퓨트)이다. 방출기 정의(VFXEmitterDef)의 모듈을 돌린다(언리얼 Niagara GPU Compute Sim).
 *
 * 그룹 하나 = 방출기 하나(디스패치 하나). 디스패치 하나가 이번 프레임의 단계를 차례로 돌고, 단계 하나의 순서는 아래와 같다.
 *   1) 생성 — 일정(C++ VFXEmitterClock 이 정한 단계마다의 수와 첫 번호)대로 풀 한도까지 살아 있는 끝에 붙인다. 버린 수는 인자 버퍼에 쌓는다.
 *      난수는 splitmix64 수열이다(64 비트 정수가 없는 SM5 를 위해 uint2 로 흉내 낸다 — x 가 아래 32 비트).
 *   2) 적분 · 깊이 충돌 · 수명 제거 — 중력 · 난류 · 항력(VFXForceDef) · 속도 · 나이를 더하고, 깊이 충돌(SW_VFX_FLAG_COLLIDE_*)이면 주 시점의 지난 프레임 깊이와 견줘 튀거나 없앤다.
 *      살아남은 입자를 다른 반쪽에 **안정 압축**한다(덩어리마다 그룹 공유 메모리의 접두사 합). 버퍼는 늘 태어난 순서다 — 띠가 정렬하지 않고 이웃을 잇는다.
 *   인스턴스 칸(dead list) — 새 입자는 빈 칸 스택 꼭대기에서 칸을 꺼내고(생성 k 번째는 꼭대기 - k), 죽은 입자는 같은 접두사 합의 죽은 차례로 꼭대기 위에 돌려준다.
 *      스택 깊이가 늘 풀 - 살아 있는 수라 원자 연산이 없고 결정적이다. 칸은 압축으로 자리가 옮겨도 입자를 따라간다(메시 입자의 인스턴스 칸이 고정된다 — vfx_mesh_instance.hlsl).
 * 단계가 끝나면 살아 있는 입자의 렌더 입력(GPUParticle — 크기 · 색은 수명 커브, 커브는 키와 접선을 올려 C++ FloatCurve 와 같은 식)을 쓰고,
 * 간접 인자(정점 수, 인스턴스 수)와 다음 디스패치가 읽을 살아 있는 수 · 지금 반쪽을 쓴다. 메시 방출기는 같은 렌더 입력을 vfx_mesh_instance.hlsl 이 인스턴스 칸으로 옮긴다.
 *
 * 깊이 충돌(VFXCollisionMethod::SceneDepth): 입자의 월드 점을 히스토리 시점의 뷰-투영으로 투영해 그 텍셀의 깊이보다 뒤이고 깊이 면에서 두께 안쪽이면
 * 닿은 것이다. 법선은 이웃 텍셀 둘의 깊이 점이 이루는 면이다(눈 쪽으로 돌린다). 화면 밖 · 카메라 뒤는 보지 않는다(VFXCollisionDef 설명의 한계).
 * 히스토리는 R32 실수 RW 텍스처다 — 컴퓨트가 에뮬 백엔드(DX11 · GL)에서 샘플 텍스처를 읽지 못해 UAV 로 읽는다(Bindless::loadRwTexture2D).
 *
 * 간접 인자 버퍼는 모든 백엔드에서 원시 버퍼(RAW UAV)라 인자를 바이트 주소로 쓴다. D3D11 은 DRAWINDIRECT_ARGS 와 BUFFER_STRUCTURED 를 함께 못 걸고 ALLOW_RAW_VIEWS 는 건다
 * (C++ `IRHIDevice::isValidBufferDesc`). 입자 상태와 렌더 입력은 따로 둔 구조 버퍼라 복사 단계가 필요 없다.
 *
 * 파티클 라이트(VFXLightDef): 렌더 입력을 쓸 때 같은 입자로 라이트 버퍼(씬 라이트 목록과 같은 버퍼 — 라이트 그리드 생산자 light_grid.hlsl 이 이어서 읽는다)의
 * GPU 구간에 점광을 쓴다. 방출기가 받은 슬롯 범위(SW_VFX_PARAM_ROW_LIGHT)의 슬롯 i 는 살아 있는 입자 i 의 빛이고(앞의 슬롯 수 개), 입자가 모자란 슬롯은
 * 반경 0 의 죽은 점광을 쓴다(그리드에 들지 않는다 — 지난 프레임의 빛이 남지 않는다). 색은 입자 색(rgb), 세기는 방출기 세기 × 입자 알파, 반경은 C++ 가 방출기 배율을 곱해 올린다.
 *
 * 바인딩 계약: 읽기 t0 매개변수(g_VFXParams), 쓰기 u0 입자 상태(방출기마다 풀 크기 × 2 — 두 반쪽), u1 렌더 입력(풀 크기), u2 간접 인자(셋 다 방출기 여럿이 나눠 쓴다, 시작은 SW_VFX_PARAM_ROW_BUFFER), u3 라이트 버퍼(라이트를 쓰는 방출기만 건다),
 * 깊이 히스토리는 RW 텍스처 슬롯 0(SW_SLOT_COMPUTE_TEXTURE_UAV0, 네이티브는 bindless 번호). 루트 상수 `VFXSimulateRootConstants`(root_constant_blocks.hlsli). C++: VFXGPUSimulation::recordEmitterPasses — 방출기마다 풀이 작으면 dispatchCompute( 1, 1, 1 ) 하나, 크면 패스마다 하나.
 *
 * 두 경로(같은 PSO - 루트 상수 `_pass` 가 고른다. 결과는 같다): 풀이 SW_VFX_MULTI_GROUP_MIN_POOL 보다 작으면 위 그대로 그룹 하나가 한 디스패치로 모든 단계를 돈다(SW_VFX_PASS_SINGLE).
 * 크면 단계마다 디스패치 셋 + 앞뒤 하나다(언리얼 Niagara GPU 의 입자 압축 · 유니티 VFX Graph 의 dead list 와 같은 선 - 그룹마다 생존 수를 세고 접두사 합으로 시작 위치를 받아 쓴다):
 *   BEGIN(그룹 1) 재생 시작이면 수를 지운다 -> 단계마다 [INTEGRATE(그룹 = 풀 / 256 올림) -> SCAN(그룹 1) -> COMPACT(그룹 = 풀 / 256 올림)] -> OUTPUT(렌더 입력 · 라이트).
 *   INTEGRATE: 슬롯 하나가 스레드 하나다. 살아 있던 슬롯은 원본 반쪽에서 읽고, 새 슬롯(살아 있는 수 이후)은 같은 난수 수열(입자 번호 + 씨앗)로 바로 만든다 - 생성 결과를 메모리에 쓰고 다시 읽는
 *     것과 값이 같고 그룹 사이 동기화가 필요 없다. 적분한 상태를 같은 슬롯에 되쓰고 생존 여부를 `_particleIndex.z` 에 남기며 그룹의 생존 수를 간접 인자 버퍼 단어(SW_VFX_ARGS_WORD_GROUP_FIRST( 풀 ) + 그룹)에 쓴다.
 *   SCAN: 그룹 수를 256 개씩 접두사 합(그룹 번호 순)해 단어를 시작 위치로 덮고, 살아 있는 수 · 반쪽 · 버린 수 · 간접 인자를 단계마다 갱신한다(압축 전 수는 SCRATCH_TOTAL).
 *   COMPACT: 그룹이 자기 슬롯에서 살아 있는 것을 슬롯 순서(= 원래 인덱스 순서, 안정)로 다른 반쪽의 시작 위치부터 쓴다. 한 단계의 입자 값 · 순서가 그룹 하나 경로와 같다.
 * 디스패치 사이는 C++ 가 UAV 장벽을 둔다(VFXGPUSimulation::recordEmitterPasses). 간접 인자는 RAW UAV 라 Load/Store 단어 주소 그대로다.
 */

/** @brief 빈 입자 상태입니다(죽은 칸 · 범위 밖 자리를 채운다). 수명 1 이라 나이 비율이 0 으로 나뉘지 않는다. */
VFXParticleState makeEmptyParticle()
{
    VFXParticleState particle;
    particle._positionAge      = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._velocityLifetime = float4( 0.0f, 0.0f, 0.0f, 1.0f );
    particle._particleIndex    = uint4( 0u, 0u, 0u, 0u );
    particle._rotation         = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    return particle;
}

SW_DECLARE_STRUCTURED_BUFFER( uint4, g_VFXParams, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( VFXParticleState, g_VFXStateRW, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( GPUParticle, g_VFXParticlesRW, 1 );
SW_DECLARE_RW_STRUCTURED_BUFFER( LightData, g_VFXLightsRW, 3 );

#include "shared/common/root_constant_blocks.hlsli"
SW_ROOT_CONSTANTS_BEGIN
{
    VFXSimulateRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END

groupshared uint s_arrScan[SW_VFX_SIMULATE_THREAD_COUNT];

uint4 loadParamRow( uint row )
{
    return g_VFXParams[SW_ROOT( g_Root )._paramBase + row];
}

/** @brief 이 방출기 인자 구간의 단어 @p word 를 읽습니다. */
uint loadArgsWord( uint word )
{
    return loadArgsWord( loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).z, word );
}

/** @brief 이 방출기 인자 구간의 단어 @p word 를 씁니다. */
void storeArgsWord( uint word, uint value )
{
    storeArgsWord( loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).z, word, value );
}

/** @brief 이 방출기 상태의 반쪽 @p stateHalf 가 시작하는 원소입니다. */
uint computeStateBase( uint stateHalf, uint poolSize )
{
    return loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).x + stateHalf * poolSize;
}

/** @brief 빈 인스턴스 칸 스택의 @p index 번째 단어입니다(인자 버퍼 안). */
uint deadSlotWord( uint index )
{
    return SW_VFX_ARGS_WORD_DEAD_FIRST + index;
}

/** @brief 재생 시작 — 빈 칸 스택을 모든 칸으로 채웁니다. 꼭대기(끝)가 0 번이라 작은 칸부터 나간다. */
void resetDeadSlots( uint firstIndex, uint stride, uint poolSize )
{
    for ( uint index = firstIndex; index < poolSize; index += stride )
        storeArgsWord( deadSlotWord( index ), poolSize - 1u - index );
}

/** @brief 압축 전 자리 @p slot 의 새 입자가 꺼낼 칸입니다. 꼭대기는 풀 - 살아 있는 수 - 1 이고 생성 k 번째(= slot - 살아 있는 수)는 그 아래 k 칸이다. */
uint popDeadSlot( uint poolSize, uint slot )
{
    return loadArgsWord( deadSlotWord( poolSize - 1u - slot ) );
}

/** @brief 행 @p firstRow 부터의 행렬(행벡터 규약)로 점을 옮깁니다(w 로 나누지 않는다). */
float4 transformPoint4( uint firstRow, float3 position )
{
    return position.x * asfloat( loadParamRow( firstRow ) ) + position.y * asfloat( loadParamRow( firstRow + 1u ) ) +
           position.z * asfloat( loadParamRow( firstRow + 2u ) ) + asfloat( loadParamRow( firstRow + 3u ) );
}

/** @brief 행 @p firstRow 부터의 행렬로 방향을 옮깁니다(이동 없음). */
float3 transformVector( uint firstRow, float3 direction )
{
    return ( direction.x * asfloat( loadParamRow( firstRow ) ) + direction.y * asfloat( loadParamRow( firstRow + 1u ) ) +
             direction.z * asfloat( loadParamRow( firstRow + 2u ) ) )
        .xyz;
}

// ------------------------------------------------------------------------------
// 64 비트 정수 흉내(uint2, x = 아래 32 비트) — C++ RandomMix::deriveSeed · mix64 · splitMix64Next 와 같은 식.
// ------------------------------------------------------------------------------
uint2 addUint64( uint2 left, uint2 right )
{
    const uint low   = left.x + right.x;
    const uint carry = low < left.x ? 1u : 0u;
    return uint2( low, left.y + right.y + carry );
}

/** @brief 32 비트 둘의 곱 전체(64 비트)입니다. 16 비트로 나눠 곱한다. */
uint2 multiplyFullUint32( uint left, uint right )
{
    const uint leftLow    = left & 0xFFFFu;
    const uint leftHigh   = left >> 16u;
    const uint rightLow   = right & 0xFFFFu;
    const uint rightHigh  = right >> 16u;
    const uint lowLow     = leftLow * rightLow;
    const uint lowHigh    = leftLow * rightHigh;
    const uint highLow    = leftHigh * rightLow;
    const uint highHigh   = leftHigh * rightHigh;
    const uint middle     = ( lowLow >> 16u ) + ( lowHigh & 0xFFFFu ) + ( highLow & 0xFFFFu );
    const uint resultLow  = ( middle << 16u ) | ( lowLow & 0xFFFFu );
    const uint resultHigh = highHigh + ( lowHigh >> 16u ) + ( highLow >> 16u ) + ( middle >> 16u );
    return uint2( resultLow, resultHigh );
}

/** @brief 64 비트 곱의 아래 64 비트입니다(C++ uint64 곱과 같다 — 넘침은 버린다). */
uint2 multiplyUint64( uint2 left, uint2 right )
{
    uint2 product = multiplyFullUint32( left.x, right.x );
    product.y += left.x * right.y + left.y * right.x;
    return product;
}

/** @brief value ^ ( value >> shift ) 입니다(0 < shift < 32). */
uint2 xorShiftRightUint64( uint2 value, uint shift )
{
    const uint2 shifted = uint2( ( value.x >> shift ) | ( value.y << ( 32u - shift ) ), value.y >> shift );
    return value ^ shifted;
}

uint2 mixUint64( uint2 value )
{
    const uint4 mixer = loadParamRow( SW_VFX_PARAM_ROW_MIXER );
    value             = multiplyUint64( xorShiftRightUint64( value, 30u ), mixer.xy );
    value             = multiplyUint64( xorShiftRightUint64( value, 27u ), mixer.zw );
    return xorShiftRightUint64( value, 31u );
}

/** @brief 수열의 다음 값을 [0, 1) 로 돌려줍니다 — 위 24 비트. */
float nextUnitFloat( inout uint2 inoutState, uint2 goldenRatio )
{
    inoutState        = addUint64( inoutState, goldenRatio );
    const uint2 mixed = mixUint64( inoutState );
    return HashMix::toUnit( mixed.y );
}

/** @brief RandomMix::deriveSeed( seed, value ) — seed ^ ( value + 황금비 + ( seed << 6 ) + ( seed >> 2 ) ). */
uint2 combineUint64( uint2 seed, uint2 value, uint2 goldenRatio )
{
    const uint2 shiftedLeft  = uint2( seed.x << 6u, ( seed.y << 6u ) | ( seed.x >> 26u ) );
    const uint2 shiftedRight = uint2( ( seed.x >> 2u ) | ( seed.y << 30u ), seed.y >> 2u );
    return seed ^ addUint64( addUint64( addUint64( value, goldenRatio ), shiftedLeft ), shiftedRight );
}

// 모듈 식(vfx_module_math.hlsli)의 벡터 칸과 float3 사이를 옮긴다 — C++ 쪽은 같은 형식이라 이 둘이 없다.
float3 toFloat3( VFXModuleVector value )
{
    return float3( value._x, value._y, value._z );
}

VFXModuleVector toModuleVector( float3 value )
{
    return VFXModuleMath::makeVector( value.x, value.y, value.z );
}

// ------------------------------------------------------------------------------
// 수명 커브 — C++ FloatCurve::evaluate 와 같은 식(양 끝은 끝 키 값, 구간은 상수 · 직선 · 에르미트).
// 이른 반환 없이 끝에서 한 번에 고른다 — 이른 반환 판은 DXC -O3 SPIR-V(spirv-opt --simplify-instructions 를 거친 것)에서 Vulkan · GL 이
// 첫 키 값을 냈다(DXIL · -Od SPIR-V 는 맞음). 지키던 GPU 테스트(옛 RenderPassGPUTest.CPUAndGPUParticleSimulationsDrawTheSameImage)는
// 3f70e665f3 에서 지워져 지금은 없다.
// ------------------------------------------------------------------------------
float evaluateCurve( uint firstRow, uint keyCount, float time )
{
    const float4 firstKey = asfloat( loadParamRow( firstRow ) );
    const float4 lastKey  = asfloat( loadParamRow( firstRow + ( keyCount - 1u ) * SW_VFX_PARAM_ROWS_PER_KEY ) );
    // time 보다 늦은 첫 키 — 그 앞 키와 구간을 이룬다(키는 시각 순이라 C++ 의 이분 탐색과 같은 구간이다).
    uint toIndex = 1u;
    while ( toIndex + 1u < keyCount && asfloat( loadParamRow( firstRow + toIndex * SW_VFX_PARAM_ROWS_PER_KEY ).x ) <= time )
    {
        ++toIndex;
    }
    toIndex               = min( toIndex, keyCount - 1u );
    const uint   fromRow  = firstRow + ( max( toIndex, 1u ) - 1u ) * SW_VFX_PARAM_ROWS_PER_KEY;
    const float4 fromKey  = asfloat( loadParamRow( fromRow ) );
    const uint4  fromMode = loadParamRow( fromRow + 1u );
    const float4 toKey    = asfloat( loadParamRow( firstRow + toIndex * SW_VFX_PARAM_ROWS_PER_KEY ) );
    const float  span     = toKey.x - fromKey.x;
    const float  ratio    = span > 0.0f ? saturate( ( time - fromKey.x ) / span ) : 0.0f;
    const float  hermite  = CurveMath::evaluateHermite( fromKey.y, fromKey.w, toKey.y, toKey.z, span, ratio );
    const float  lerped   = fromKey.y + ( toKey.y - fromKey.y ) * ratio;
    float        value    = fromMode.y != 0u ? lerped : hermite;
    value                 = ( fromMode.x != 0u || span <= 0.0f ) ? fromKey.y : value;
    value                 = time >= lastKey.x ? lastKey.y : value;
    value                 = ( keyCount == 1u || time <= firstKey.x ) ? firstKey.y : value;
    return value;
}

/** @brief 시뮬레이션 공간 @p position 의 난류 가속입니다(식은 VFXModuleMath::computeTurbulence). 세기가 0 이면 0 이다. */
float3 computeTurbulence( float3 position, float4 force )
{
    float3 acceleration = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( force.y > 0.0f )
        acceleration = toFloat3( VFXModuleMath::computeTurbulence( toModuleVector( position ), force.y, force.z ) );
    return acceleration;
}

/**
 * @brief 입자 번호 @p particleIndex 의 처음 상태입니다. 수명 → 속도 x → y → z → 생성 모양 셋 → 각 → 각속도 순으로 난수를 하나씩 쓴다.
 * @details 모양은 늘 난수 셋을 쓴다. 원판이 하나를 버려도 회전의 수열이 모양에 따라 바뀌지 않는다.
 */
VFXParticleState makeParticle( uint2 particleIndex )
{
    const uint4  seedRow     = loadParamRow( SW_VFX_PARAM_ROW_SEED );
    const float4 velocityMin = asfloat( loadParamRow( SW_VFX_PARAM_ROW_VELOCITY_MIN ) );
    const float4 velocityMax = asfloat( loadParamRow( SW_VFX_PARAM_ROW_VELOCITY_MAX ) );
    uint2        state       = combineUint64( seedRow.xy, particleIndex, seedRow.zw );

    VFXParticleState particle;
    particle._velocityLifetime.w   = VFXModuleMath::interpolate( velocityMin.w, velocityMax.w, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.x   = VFXModuleMath::interpolate( velocityMin.x, velocityMax.x, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.y   = VFXModuleMath::interpolate( velocityMin.y, velocityMax.y, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.z   = VFXModuleMath::interpolate( velocityMin.z, velocityMax.z, nextUnitFloat( state, seedRow.zw ) );
    const float          shapeU0   = nextUnitFloat( state, seedRow.zw );
    const float          shapeU1   = nextUnitFloat( state, seedRow.zw );
    const float          shapeU2   = nextUnitFloat( state, seedRow.zw );
    const float4         shapeRow  = asfloat( loadParamRow( SW_VFX_PARAM_ROW_SPAWN_SHAPE ) );
    const float4         radiusRow = asfloat( loadParamRow( SW_VFX_PARAM_ROW_SPAWN_RADIUS ) );
    const VFXSpawnSample spawn     = VFXModuleMath::computeSpawnOffset( asuint( shapeRow.w ), toModuleVector( shapeRow.xyz ), radiusRow.x, radiusRow.y, radiusRow.z, shapeU0, shapeU1, shapeU2 );
    particle._positionAge          = float4( toFloat3( spawn._offset ), 0.0f );
    particle._velocityLifetime.xyz += toFloat3( spawn._direction ) * radiusRow.w;
    const float4 rotation   = asfloat( loadParamRow( SW_VFX_PARAM_ROW_ROTATION ) );
    particle._rotation      = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._rotation.x    = VFXModuleMath::interpolate( rotation.x, rotation.y, nextUnitFloat( state, seedRow.zw ) );
    particle._rotation.y    = VFXModuleMath::interpolate( rotation.z, rotation.w, nextUnitFloat( state, seedRow.zw ) );
    particle._particleIndex = uint4( particleIndex, 0u, 0u );
    // 시뮬레이션 공간으로 — 로컬 공간은 단위 행렬이라 값이 그대로다.
    particle._positionAge.xyz      = transformPoint4( SW_VFX_PARAM_ROW_EMITTER_TO_SIMULATION, particle._positionAge.xyz ).xyz;
    particle._velocityLifetime.xyz = transformVector( SW_VFX_PARAM_ROW_EMITTER_TO_SIMULATION, particle._velocityLifetime.xyz );
    return particle;
}

// ------------------------------------------------------------------------------
// 깊이 충돌 — 주 시점의 지난 프레임 깊이(FrameRenderer 의 깊이 히스토리)와 견준다.
// ------------------------------------------------------------------------------
/** @brief 히스토리 텍셀 @p texel 의 깊이를 월드 점으로 되돌립니다(텍셀 가운데). */
float3 computeDepthWorldPoint( int2 texel, float2 size, uint historyIndex )
{
    const float  depth = Bindless::loadRwTexture2D( historyIndex, uint2( texel ) ).x;
    const float2 uv    = ( float2( texel ) + 0.5f ) / size;
    const float2 ndc   = float2( uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f );
    const float4 world = transformPoint4( SW_VFX_PARAM_ROW_DEPTH_INVERSE_VIEW_PROJ, float3( ndc, depth ) );
    return world.xyz / world.w;
}

/**
 * @brief 입자 하나의 깊이 충돌입니다. 닿지 않았으면 그대로 두고, 없애기면 @p outKilled 를 켜고, 튀기면 위치 · 속도를 고칩니다(시뮬레이션 공간).
 * @details 튀기 — 법선 성분을 반발 계수만큼 뒤집고 접선 성분을 마찰만큼 줄인다. 면에서 멀어지는 중이면 튀기지 않는다(같은 면에 다시 걸린다).
 */
void resolveDepthCollision( inout VFXParticleState inoutParticle, uint flags, out bool outKilled )
{
    outKilled          = false;
    const float3 world = transformPoint4( SW_VFX_PARAM_ROW_WORLD, inoutParticle._positionAge.xyz ).xyz;
    const float4 clip  = transformPoint4( SW_VFX_PARAM_ROW_DEPTH_VIEW_PROJ, world );
    if ( clip.w <= 1e-4f )
        return; // 카메라 뒤
    const float3 ndc       = clip.xyz / clip.w;
    const bool   bOnScreen = abs( ndc.x ) <= 1.0f && abs( ndc.y ) <= 1.0f && 0.0f <= ndc.z && ndc.z <= 1.0f;
    if ( bOnScreen == false )
        return; // 화면 밖은 깊이가 없다
    const uint4  info  = loadParamRow( SW_VFX_PARAM_ROW_DEPTH_INFO );
    const float2 size  = float2( info.xy );
    const float2 uv    = float2( ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f );
    const int2   texel = clamp( int2( uv * size ), int2( 0, 0 ), int2( info.xy ) - 1 );
    const float  depth = Bindless::loadRwTexture2D( info.z, uint2( texel ) ).x;
    if ( ndc.z <= depth )
        return; // 깊이 면 앞이다

    const float3 surface     = computeDepthWorldPoint( texel, size, info.z );
    const float4 eyeRow      = asfloat( loadParamRow( SW_VFX_PARAM_ROW_DEPTH_EYE ) );
    const float4 collision   = asfloat( loadParamRow( SW_VFX_PARAM_ROW_COLLISION ) );
    const float  penetration = length( world - eyeRow.xyz ) - length( surface - eyeRow.xyz );
    if ( penetration > collision.w )
        return; // 두께보다 뒤 — 다른 물체 뒤에 가려진 자리라 닿은 것이 아니다
    if ( ( flags & SW_VFX_FLAG_COLLIDE_KILL ) != 0u )
    {
        outKilled = true;
        return;
    }

    // 법선 — 이웃 텍셀 둘의 깊이 점이 이루는 면. 가장자리는 안쪽 이웃을 쓴다.
    const int2   stepX        = int2( texel.x + 1 < int( info.x ) ? 1 : -1, 0 );
    const int2   stepY        = int2( 0, texel.y + 1 < int( info.y ) ? 1 : -1 );
    const float3 alongX       = ( computeDepthWorldPoint( texel + stepX, size, info.z ) - surface ) * float( stepX.x );
    const float3 alongY       = ( computeDepthWorldPoint( texel + stepY, size, info.z ) - surface ) * float( stepY.y );
    float3       normal       = cross( alongX, alongY );
    const float  normalLength = length( normal );
    if ( normalLength <= 1e-8f )
        return; // 기울기가 없다(깊이가 같은 텍셀) — 면을 정할 수 없다
    normal /= normalLength;
    if ( dot( normal, eyeRow.xyz - surface ) < 0.0f )
        normal = -normal;

    float3      velocity    = transformVector( SW_VFX_PARAM_ROW_WORLD, inoutParticle._velocityLifetime.xyz );
    const float normalSpeed = dot( velocity, normal );
    if ( normalSpeed >= 0.0f )
        return; // 이미 면에서 멀어진다
    velocity                            = toFloat3( VFXModuleMath::computeBounceVelocity( toModuleVector( velocity ), toModuleVector( normal ), collision.x, collision.y ) );
    const float3 bouncedWorld           = surface + normal * collision.z;
    inoutParticle._positionAge.xyz      = transformPoint4( SW_VFX_PARAM_ROW_INVERSE_WORLD, bouncedWorld ).xyz;
    inoutParticle._velocityLifetime.xyz = transformVector( SW_VFX_PARAM_ROW_INVERSE_WORLD, velocity );
}

/** @brief 힘장 @p fieldIndex 를 매개변수 행에서 읽습니다. */
VFXForceField loadForceField( uint fieldIndex )
{
    const uint    row      = SW_VFX_PARAM_ROW_FIELD_FIRST + fieldIndex * SW_VFX_FIELD_ROWS;
    const uint4   center   = loadParamRow( row );
    const uint4   extents  = loadParamRow( row + 1u );
    const float4  axisDrag = asfloat( loadParamRow( row + 2u ) );
    const float4  strength = asfloat( loadParamRow( row + 3u ) );
    VFXForceField field;
    field._center       = toModuleVector( asfloat( center.xyz ) );
    field._direction    = center.w;
    field._halfExtents  = toModuleVector( asfloat( extents.xyz ) );
    field._shape        = extents.w;
    field._axis         = toModuleVector( axisDrag.xyz );
    field._drag         = axisDrag.w;
    field._strength     = toModuleVector( strength.xyz );
    field._gravityScale = strength.w;
    field._flow         = toModuleVector( asfloat( loadParamRow( row + 4u ) ).xyz );
    field._padding      = 0.0f;
    return field;
}

/** @brief 바람 · 힘장을 속도에 먹입니다(월드에서 계산해 시뮬레이션 공간으로 되돌린다). */
void applyForceEnvironment( inout VFXParticleState inoutParticle, float3 gravity, float stepSeconds )
{
    const float4 wind       = asfloat( loadParamRow( SW_VFX_PARAM_ROW_WIND ) );
    const uint4  fieldInfo  = loadParamRow( SW_VFX_PARAM_ROW_FIELD_INFO );
    const float  fieldScale = asfloat( fieldInfo.y );
    // 읽지 않는 방출기는 행렬 곱도 하지 않는다(값이 비트까지 그대로다).
    SW_BRANCH if ( wind.w <= 0.0f && ( fieldInfo.x == 0u || fieldScale <= 0.0f ) )
        return;
    const float3    position     = transformPoint4( SW_VFX_PARAM_ROW_WORLD, inoutParticle._positionAge.xyz ).xyz;
    const float3    worldGravity = transformVector( SW_VFX_PARAM_ROW_WORLD, gravity );
    VFXModuleVector velocity     = toModuleVector( transformVector( SW_VFX_PARAM_ROW_WORLD, inoutParticle._velocityLifetime.xyz ) );
    velocity                     = VFXModuleMath::applyWind( velocity, toModuleVector( wind.xyz ), wind.w, stepSeconds );
    for ( uint fieldIndex = 0u; fieldIndex < fieldInfo.x; ++fieldIndex )
    {
        velocity = VFXModuleMath::applyField( loadForceField( fieldIndex ), toModuleVector( position ), velocity, toModuleVector( worldGravity ), fieldScale, stepSeconds );
    }
    inoutParticle._velocityLifetime.xyz = transformVector( SW_VFX_PARAM_ROW_INVERSE_WORLD, toFloat3( velocity ) );
}

// ------------------------------------------------------------------------------
// 군집(VFXBoidsDef) — 해시 격자의 연결 목록을 인자 버퍼에 두고 이웃만 본다(언리얼 Niagara Neighbor Grid 3D). 그림에만 쓰는 값이라 강체를 밀지 않는다.
// 한 단계 = 격자 비우기 -> 엮기 -> 번호순 목록 -> 이웃(passBoids) 이고 사이마다 C++ 가 UAV 장벽을 둔다(VFXGPUSimulation::recordEmitterPasses).
// ------------------------------------------------------------------------------
int3 boidCell( float3 position, float neighborRadius )
{
    return int3( floor( position / neighborRadius ) );
}

/** @brief 살아 있는 입자 @p slot 이 든 해시 칸입니다. */
uint boidBucket( uint poolSize, uint slot )
{
    const float radius     = asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS ).x );
    const uint  sourceBase = computeStateBase( loadArgsWord( SW_VFX_ARGS_WORD_HALF ), poolSize );
    const int3  cell       = boidCell( g_VFXStateRW[sourceBase + slot]._positionAge.xyz, radius );
    return VFXModuleMath::hashBoidCell( cell.x, cell.y, cell.z, SW_VFX_BOIDS_CELL_COUNT );
}

/**
 * 격자 짓기 — 패스 셋이고 모두 스레드 하나가 칸 · 입자 하나다.
 *   CLEAR: 칸 머리(번호순 목록)와 임시 목록 머리를 비운다.
 *   LINK:  입자마다 제 칸의 임시 목록 머리를 원자 교환으로 자기 번호 + 1 로 바꾸고, 받은 옛 머리를 제 다음 칸에 적는다. 목록 순서는 스레드가 돈 순서라 실행마다 다르다.
 *   ORDER: 입자마다 제 칸의 임시 목록을 끝까지 훑어 자기 바로 앞 번호(VFXModuleMath::pickBoidLower)를 다음 번호로 적고, 더 큰 번호가 없으면 칸 머리에 자기를 적는다.
 * 결과는 번호 내림차순 목록 하나뿐이라 실행마다 같고, 이웃 패스(passBoids)는 그 목록만 읽는다. 원자 연산은 LINK 의 교환 하나다(비교 교환은 약한 판이 헛실패해 쓰지 않는다).
 * ORDER 의 비용은 칸에 든 입자 수의 제곱이다. 분리 가중이 0 이거나 응집이 이기면 무리가 한 칸에 몰리므로 C++ 가 풀 크기를 막는다(VFXEmitterDef::kMaxGPUBoidParticles).
 */
void passGridClear( uint thread, uint group )
{
    const uint poolSize = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint cell     = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    if ( cell >= SW_VFX_BOIDS_CELL_COUNT )
        return;
    storeArgsWord( SW_VFX_ARGS_WORD_GRID_FIRST( poolSize ) + cell, 0xFFFFFFFFu );
    storeArgsWord( SW_VFX_ARGS_WORD_GRID_LINK_FIRST( poolSize ) + cell, 0u );
}

void passGridLink( uint thread, uint group )
{
    const uint poolSize = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint slot     = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    // fxc 는 원자 연산이 든 분기를 펴지 못한다(flattened side effect) — 이른 반환 대신 분기에 넣는다.
    SW_BRANCH if ( slot < loadArgsWord( SW_VFX_ARGS_WORD_ALIVE ) )
    {
        const uint linkFirst = SW_VFX_ARGS_WORD_GRID_LINK_FIRST( poolSize );
        uint       previous;
        g_VFXArgsRW.InterlockedExchange( ( loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).z + linkFirst + boidBucket( poolSize, slot ) ) * 4u, slot + 1u, previous );
        storeArgsWord( linkFirst + SW_VFX_BOIDS_CELL_COUNT + slot, previous );
    }
}

void passGridOrder( uint thread, uint group )
{
    const uint poolSize   = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint slot       = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    const uint aliveCount = loadArgsWord( SW_VFX_ARGS_WORD_ALIVE );
    if ( slot >= aliveCount )
        return;
    const uint headFirst = SW_VFX_ARGS_WORD_GRID_FIRST( poolSize );
    const uint linkFirst = SW_VFX_ARGS_WORD_GRID_LINK_FIRST( poolSize );
    const uint bucket    = boidBucket( poolSize, slot );
    const uint self      = slot + 1u;
    uint       lower     = 0u;
    bool       bLargest  = true;
    uint       other     = loadArgsWord( linkFirst + bucket );
    for ( uint visit = 0u; visit < aliveCount && other != 0u; ++visit )
    {
        lower    = VFXModuleMath::pickBoidLower( lower, other, self );
        bLargest = bLargest && other <= self;
        other    = loadArgsWord( linkFirst + SW_VFX_BOIDS_CELL_COUNT + other - 1u );
    }
    storeArgsWord( headFirst + SW_VFX_BOIDS_CELL_COUNT + slot, lower - 1u ); // 앞 번호가 없으면 0 - 1 = 끝 표시(0xFFFFFFFF)
    if ( bLargest )
        storeArgsWord( headFirst + bucket, slot );
}

/**
 * @brief 이웃 27 칸을 훑어 가속을 `_rotation.zw` · `_particleIndex.z` 에 적습니다. 이웃의 위치 · 속도는 이 패스가 고치지 않아 읽기 · 쓰기가 겹치지 않는다.
 */
void passBoids( uint thread, uint group )
{
    const uint poolSize   = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint slot       = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    const uint aliveCount = loadArgsWord( SW_VFX_ARGS_WORD_ALIVE );
    if ( slot >= aliveCount )
        return;
    const uint   sourceBase = computeStateBase( loadArgsWord( SW_VFX_ARGS_WORD_HALF ), poolSize );
    const uint   headFirst  = SW_VFX_ARGS_WORD_GRID_FIRST( poolSize );
    const uint   nextFirst  = headFirst + SW_VFX_BOIDS_CELL_COUNT;
    const float4 shape      = asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS ) );
    const float4 rule       = asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS + 1u ) );
    const float3 obstacle   = transformPoint4( SW_VFX_PARAM_ROW_EMITTER_TO_SIMULATION, asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS + 2u ) ).xyz ).xyz;
    const float3 position   = g_VFXStateRW[sourceBase + slot]._positionAge.xyz;
    const float3 velocity   = g_VFXStateRW[sourceBase + slot]._velocityLifetime.xyz;
    const int3   home       = boidCell( position, shape.x );
    VFXBoidSum   sum        = VFXModuleMath::makeBoidSum();
    for ( uint neighborCell = 0u; neighborCell < 27u && sum._count < float( SW_VFX_BOIDS_MAX_NEIGHBORS ); ++neighborCell )
    {
        const int3 cell  = home + int3( int( neighborCell % 3u ) - 1, int( ( neighborCell / 3u ) % 3u ) - 1, int( neighborCell / 9u ) - 1 );
        uint       other = loadArgsWord( headFirst + VFXModuleMath::hashBoidCell( cell.x, cell.y, cell.z, SW_VFX_BOIDS_CELL_COUNT ) );
        for ( uint visit = 0u; visit < aliveCount && other != 0xFFFFFFFFu && sum._count < float( SW_VFX_BOIDS_MAX_NEIGHBORS ); ++visit )
        {
            const float3 otherPosition = g_VFXStateRW[sourceBase + other]._positionAge.xyz;
            // 다른 칸이 같은 해시 칸에 섞여 있다 — 지금 보는 칸의 것만 세어 두 번 세지 않는다.
            if ( all( boidCell( otherPosition, shape.x ) == cell ) )
                sum = VFXModuleMath::addBoidNeighbor( sum, toModuleVector( position ), toModuleVector( otherPosition ), toModuleVector( g_VFXStateRW[sourceBase + other]._velocityLifetime.xyz ),
                                                      shape.x, shape.y );
            other = loadArgsWord( nextFirst + other );
        }
    }
    const float3 steering                            = toFloat3( VFXModuleMath::computeBoidSteering( sum, toModuleVector( position ), toModuleVector( velocity ), shape.z, shape.w, rule.x ) ) +
                                                       toFloat3( VFXModuleMath::computeAvoidance( toModuleVector( position ), toModuleVector( obstacle ), rule.z, rule.w ) );
    g_VFXStateRW[sourceBase + slot]._rotation.z      = steering.x;
    g_VFXStateRW[sourceBase + slot]._rotation.w      = steering.y;
    g_VFXStateRW[sourceBase + slot]._particleIndex.z = asuint( steering.z );
}

/** @brief 입자 하나의 한 단계(중력 · 난류 · 항력 · 속도 · 나이 · 깊이 충돌)와 생존 판정입니다. 두 경로가 같이 쓴다. */
bool integrateParticle( inout VFXParticleState inoutParticle, float4 gravity, uint flags, bool bCollideDepth )
{
    const float4 force = asfloat( loadParamRow( SW_VFX_PARAM_ROW_FORCE ) );
    inoutParticle._velocityLifetime.xyz += gravity.xyz * gravity.w;
    inoutParticle._velocityLifetime.xyz += computeTurbulence( inoutParticle._positionAge.xyz, force ) * gravity.w;
    inoutParticle._velocityLifetime.xyz *= VFXModuleMath::computeDragFactor( force.x, gravity.w );
    applyForceEnvironment( inoutParticle, gravity.xyz, gravity.w );
    inoutParticle._positionAge.xyz += inoutParticle._velocityLifetime.xyz * gravity.w;
    inoutParticle._positionAge.w += gravity.w;
    bool bKilled = false;
    if ( bCollideDepth )
        resolveDepthCollision( inoutParticle, flags, bKilled );
    return inoutParticle._positionAge.w < inoutParticle._velocityLifetime.w && bKilled == false;
}

/** @brief 스레드마다 한 값의 포함 접두사 합(Hillis-Steele)입니다. 입력은 호출 전에 s_arrScan[thread] 에 쓰고 동기화한다. 결과는 s_arrScan 에 있고 끝에 동기화했다. */
void inclusiveScanGroup( uint thread )
{
    for ( uint offset = 1u; offset < SW_VFX_SIMULATE_THREAD_COUNT; offset <<= 1u )
    {
        const uint added = thread >= offset ? s_arrScan[thread - offset] : 0u;
        GroupMemoryBarrierWithGroupSync();
        s_arrScan[thread] += added;
        GroupMemoryBarrierWithGroupSync();
    }
}

/**
 * @brief 렌더 입력 · 파티클 라이트를 씁니다 — 크기 · 색은 수명 비율의 커브다.
 * @param firstIndex 이 스레드의 첫 출력 번호, @p stride 다음 번호까지의 간격(그룹 하나 경로는 스레드 수, 다중 그룹은 그룹 수 x 스레드 수).
 * @details 파티클 라이트 - 슬롯 i 는 입자 i 의 빛이라 같은 반복에서 쓴다(슬롯 수가 살아 있는 수보다 크면 남는 슬롯은 죽은 빛). 슬롯 수 0 이면 반복 범위가 살아 있는 수 그대로다.
 */
void writeRenderOutput( uint firstIndex, uint stride, uint poolSize, uint aliveCount, uint currentHalf )
{
    const uint4 curveSizeRed   = loadParamRow( SW_VFX_PARAM_ROW_CURVE_SIZE_RED );
    const uint4 curveGreenBlue = loadParamRow( SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE );
    const uint4 curveAlpha     = loadParamRow( SW_VFX_PARAM_ROW_CURVE_ALPHA );
    const uint  currentBase    = computeStateBase( currentHalf, poolSize );
    const uint  renderFirst    = loadParamRow( SW_VFX_PARAM_ROW_BUFFER ).y;
    const uint4 lightRow       = loadParamRow( SW_VFX_PARAM_ROW_LIGHT );
    const uint  lightCount     = lightRow.y;
    const uint  outputCount    = max( aliveCount, lightCount );
    // 사용자 파라미터 — 커브가 낸 색 · 크기에 곱한다. 시뮬레이션 상태에는 들어가지 않는다.
    const float4 userTint      = asfloat( loadParamRow( SW_VFX_PARAM_ROW_USER_TINT ) );
    const float  userSizeScale = asfloat( loadParamRow( SW_VFX_PARAM_ROW_USER_SIZE ).x );
    for ( uint outputIndex = firstIndex; outputIndex < outputCount; outputIndex += stride )
    {
        const bool  bAlive = outputIndex < aliveCount;
        GPUParticle output;
        output._positionSize = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        output._color        = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        output._rotationLife = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        output._velocity     = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        if ( bAlive )
        {
            const VFXParticleState particle             = g_VFXStateRW[currentBase + outputIndex];
            const float            lifeRatio            = particle._positionAge.w / particle._velocityLifetime.w;
            output._positionSize                        = float4( particle._positionAge.xyz, evaluateCurve( curveSizeRed.x, curveSizeRed.y, lifeRatio ) * userSizeScale );
            output._color                               = float4( evaluateCurve( curveSizeRed.z, curveSizeRed.w, lifeRatio ), evaluateCurve( curveGreenBlue.x, curveGreenBlue.y, lifeRatio ),
                                                                  evaluateCurve( curveGreenBlue.z, curveGreenBlue.w, lifeRatio ), evaluateCurve( curveAlpha.x, curveAlpha.y, lifeRatio ) ) *
                                                          userTint;
            output._rotationLife                        = float4( VFXModuleMath::computeRotationAngle( particle._rotation.x, particle._rotation.y, particle._positionAge.w ), lifeRatio, 0.0f, 0.0f );
            output._velocity                            = float4( particle._velocityLifetime.xyz, 0.0f );
            g_VFXParticlesRW[renderFirst + outputIndex] = output;
            storeArgsWord( SW_VFX_ARGS_WORD_ALIVE_SLOT_FIRST( poolSize ) + outputIndex, particle._particleIndex.w ); // 메시 인스턴스 쓰기가 렌더 입력 순서로 칸을 읽는다
        }
        if ( outputIndex < lightCount )
        {
            LightData light;
            light._positionRadius                   = float4( transformPoint4( SW_VFX_PARAM_ROW_WORLD, output._positionSize.xyz ).xyz, bAlive ? asfloat( lightRow.z ) : 0.0f );
            light._colorIntensity                   = float4( output._color.rgb, asfloat( lightRow.w ) * output._color.a );
            light._directionType                    = float4( 0.0f, 0.0f, 0.0f, (float)SW_LIGHT_TYPE_POINT );
            light._params                           = float4( 0.0f, 0.0f, 0.0f, 0.0f );
            light._extra                            = float4( 0.0f, 0.0f, 0.0f, 0.0f );
            g_VFXLightsRW[lightRow.x + outputIndex] = light;
        }
    }
}

/** @brief 간접 인자의 그리기 부분(정점 수 · 인스턴스 수)을 씁니다. 띠는 마디 수(살아 있는 수 - 1)다. */
void storeDrawArgs( uint vertexCount, uint aliveCount, uint flags )
{
    const bool bRibbon       = ( flags & SW_VFX_FLAG_RIBBON ) != 0u;
    const uint instanceCount = bRibbon ? ( aliveCount >= 2u ? aliveCount - 1u : 0u ) : aliveCount;
    storeArgsWord( 0u, vertexCount );
    storeArgsWord( 1u, instanceCount );
    storeArgsWord( 2u, 0u );
    storeArgsWord( 3u, 0u );
}

// ------------------------------------------------------------------------------
// 그룹 하나 경로 - 한 디스패치가 모든 단계를 돈다.
// ------------------------------------------------------------------------------
void simulateSingleGroup( uint thread )
{
    const uint4  header        = loadParamRow( SW_VFX_PARAM_ROW_HEADER );
    const uint   poolSize      = header.x;
    const uint   stepCount     = header.y;
    const uint   flags         = header.z;
    const float4 gravity       = asfloat( loadParamRow( SW_VFX_PARAM_ROW_GRAVITY ) );
    const bool   bReset        = ( flags & SW_VFX_FLAG_RESET ) != 0u;
    const bool   bCollideDepth = ( flags & ( SW_VFX_FLAG_COLLIDE_BOUNCE | SW_VFX_FLAG_COLLIDE_KILL ) ) != 0u && ( flags & SW_VFX_FLAG_DEPTH_READY ) != 0u;
    // 살아 있는 수 · 반쪽 · 버린 수는 모든 스레드가 같은 값을 레지스터에 든다(같은 식으로 고친다) - 그룹 공유 메모리로 나누지 않는다.
    uint aliveCount   = bReset ? 0u : loadArgsWord( SW_VFX_ARGS_WORD_ALIVE );
    uint currentHalf  = bReset ? 0u : loadArgsWord( SW_VFX_ARGS_WORD_HALF );
    uint droppedCount = bReset ? 0u : loadArgsWord( SW_VFX_ARGS_WORD_DROPPED );
    if ( bReset )
        resetDeadSlots( thread, SW_VFX_SIMULATE_THREAD_COUNT, poolSize );
    SW_STORAGE_BARRIER_WITH_GROUP_SYNC();

    for ( uint stepIndex = 0u; stepIndex < stepCount; ++stepIndex )
    {
        // 1) 생성 - 풀이 차면 뒤쪽 번호를 버린다(번호는 일정이 이미 썼다).
        const uint4 spawn        = loadParamRow( SW_VFX_PARAM_ROW_FIRST_STEP + stepIndex );
        const uint  createdCount = min( spawn.x, poolSize - aliveCount );
        const uint  sourceBase   = computeStateBase( currentHalf, poolSize );
        droppedCount += spawn.x - createdCount;
        for ( uint spawnIndex = thread; spawnIndex < createdCount; spawnIndex += SW_VFX_SIMULATE_THREAD_COUNT )
        {
            VFXParticleState created                           = makeParticle( addUint64( spawn.yz, uint2( spawnIndex, 0u ) ) );
            created._particleIndex.w                           = popDeadSlot( poolSize, aliveCount + spawnIndex );
            g_VFXStateRW[sourceBase + aliveCount + spawnIndex] = created;
        }
        // 꺼낸 칸을 다 읽은 뒤에 아래 죽은 입자가 같은 스택 자리에 돌려준다.
        SW_STORAGE_BARRIER_WITH_GROUP_SYNC();

        // 2) 적분 · 충돌 · 수명 제거 - 다른 반쪽에 태어난 순서 그대로 압축한다.
        const uint totalCount = aliveCount + createdCount;
        const uint targetBase = computeStateBase( 1u - currentHalf, poolSize );
        const uint deadBase   = poolSize - totalCount; // 생성이 꺼낸 뒤의 스택 깊이 — 죽은 입자는 그 위에 죽은 차례로 돌려준다
        uint       written    = 0u;
#if defined( SW_NO_SYNC_IN_DIVERGENT_LOOP )
        // 살아 있는 수(UAV 에서 읽은 값)로 끝나는 반복 안에 동기화를 둘 수 없다(common.hlsli) - 풀 전체(매개변수 SRV 의 값)를 돌고
        // 수 밖의 칸은 죽은 입자로 센다(위 slot < totalCount). 결과는 같고 덩어리 수만 풀 크기를 따른다.
        const uint chunkLimit = poolSize;
#else
        const uint chunkLimit = totalCount;
#endif
        for ( uint chunkFirst = 0u; chunkFirst < chunkLimit; chunkFirst += SW_VFX_SIMULATE_THREAD_COUNT )
        {
            const uint       slot     = chunkFirst + thread;
            bool             bAlive   = false;
            VFXParticleState particle = makeEmptyParticle();
            if ( slot < totalCount )
            {
                particle = g_VFXStateRW[sourceBase + slot];
                bAlive   = integrateParticle( particle, gravity, flags, bCollideDepth );
            }
            // 포함 접두사 합. 읽기와 쓰기 사이에 동기화를 둔다.
            s_arrScan[thread] = bAlive ? 1u : 0u;
            GroupMemoryBarrierWithGroupSync();
            inclusiveScanGroup( thread );
            if ( bAlive )
                g_VFXStateRW[targetBase + written + s_arrScan[thread] - 1u] = particle;
            else if ( slot < totalCount )
                storeArgsWord( deadSlotWord( deadBase + slot - ( written + s_arrScan[thread] ) ), particle._particleIndex.w ); // 앞의 죽은 수 = 자리 - 앞의 산 수
            written += s_arrScan[SW_VFX_SIMULATE_THREAD_COUNT - 1u];
            GroupMemoryBarrierWithGroupSync();
        }
        SW_STORAGE_BARRIER_WITH_GROUP_SYNC();
        aliveCount  = written;
        currentHalf = 1u - currentHalf;
    }

    writeRenderOutput( thread, SW_VFX_SIMULATE_THREAD_COUNT, poolSize, aliveCount, currentHalf );

    if ( thread == 0u )
    {
        storeDrawArgs( header.w, aliveCount, flags );
        storeArgsWord( SW_VFX_ARGS_WORD_ALIVE, aliveCount );
        storeArgsWord( SW_VFX_ARGS_WORD_HALF, currentHalf );
        storeArgsWord( SW_VFX_ARGS_WORD_DROPPED, droppedCount );
    }
}

// ------------------------------------------------------------------------------
// 다중 그룹 경로 - 패스마다 디스패치 하나(파일 머리 설명).
// ------------------------------------------------------------------------------
/** @brief 재생 시작이면 수를 지우고 인자를 비우며 빈 칸 스택을 채웁니다. 디스패치는 재생 시작에만 한다. */
void passBegin( uint thread )
{
    const uint4 header = loadParamRow( SW_VFX_PARAM_ROW_HEADER );
    if ( ( header.z & SW_VFX_FLAG_RESET ) == 0u )
        return;
    resetDeadSlots( thread, SW_VFX_SIMULATE_THREAD_COUNT, header.x );
    if ( thread != 0u )
        return;
    storeDrawArgs( header.w, 0u, header.z );
    storeArgsWord( SW_VFX_ARGS_WORD_ALIVE, 0u );
    storeArgsWord( SW_VFX_ARGS_WORD_HALF, 0u );
    storeArgsWord( SW_VFX_ARGS_WORD_DROPPED, 0u );
}

/** @brief 단계 @p stepIndex 의 생성 · 적분 · 생존 표시와 그룹의 생존 수입니다. 새 슬롯은 난수 수열로 바로 만든다(그룹 사이 동기화 없이 - 파일 머리 설명). */
void passIntegrate( uint thread, uint group, uint stepIndex )
{
    const uint4  header        = loadParamRow( SW_VFX_PARAM_ROW_HEADER );
    const uint   poolSize      = header.x;
    const uint   flags         = header.z;
    const float4 gravity       = asfloat( loadParamRow( SW_VFX_PARAM_ROW_GRAVITY ) );
    const bool   bCollideDepth = ( flags & ( SW_VFX_FLAG_COLLIDE_BOUNCE | SW_VFX_FLAG_COLLIDE_KILL ) ) != 0u && ( flags & SW_VFX_FLAG_DEPTH_READY ) != 0u;
    const uint   aliveCount    = loadArgsWord( SW_VFX_ARGS_WORD_ALIVE );
    const uint   currentHalf   = loadArgsWord( SW_VFX_ARGS_WORD_HALF );
    const uint4  spawn         = loadParamRow( SW_VFX_PARAM_ROW_FIRST_STEP + stepIndex );
    const uint   createdCount  = min( spawn.x, poolSize - aliveCount );
    const uint   totalCount    = aliveCount + createdCount;
    const uint   slot          = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    const uint   sourceBase    = computeStateBase( currentHalf, poolSize );

    bool bAlive = false;
    if ( slot < totalCount )
    {
        VFXParticleState particle;
        if ( slot < aliveCount )
        {
            particle               = g_VFXStateRW[sourceBase + slot];
            const float4 boidShape = asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS ) );
            SW_BRANCH if ( boidShape.x > 0.0f )
            {
                // 군집 패스가 적은 가속 — 막 태어난 입자(아래 갈래)는 다음 단계부터 받는다.
                const float  maxSpeed          = asfloat( loadParamRow( SW_VFX_PARAM_ROW_BOIDS + 1u ).y );
                const float3 steering          = float3( particle._rotation.z, particle._rotation.w, asfloat( particle._particleIndex.z ) );
                particle._velocityLifetime.xyz = toFloat3( VFXModuleMath::clampSpeed( toModuleVector( particle._velocityLifetime.xyz + steering * gravity.w ), maxSpeed ) );
                particle._rotation.zw          = float2( 0.0f, 0.0f );
            }
        }
        else
        {
            particle                  = makeParticle( addUint64( spawn.yz, uint2( slot - aliveCount, 0u ) ) );
            particle._particleIndex.w = popDeadSlot( poolSize, slot ); // 돌려주기는 압축 패스(다른 디스패치)라 읽기와 겹치지 않는다
        }
        bAlive                          = integrateParticle( particle, gravity, flags, bCollideDepth );
        particle._particleIndex.z       = bAlive ? 1u : 0u; // 압축 패스가 읽는 생존 표시(칸의 빈칸)
        g_VFXStateRW[sourceBase + slot] = particle;
    }
    s_arrScan[thread] = bAlive ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();
    for ( uint stride = SW_VFX_SIMULATE_THREAD_COUNT / 2u; stride > 0u; stride >>= 1u )
    {
        if ( thread < stride )
            s_arrScan[thread] += s_arrScan[thread + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if ( thread == 0u )
        storeArgsWord( SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) + group, s_arrScan[0] );
}

/** @brief 그룹별 생존 수를 그룹 번호 순으로 접두사 합해 시작 위치로 덮고, 단계가 끝난 뒤의 수 · 반쪽 · 버린 수 · 간접 인자를 씁니다. */
void passScan( uint thread, uint stepIndex )
{
    const uint4 header       = loadParamRow( SW_VFX_PARAM_ROW_HEADER );
    const uint  poolSize     = header.x;
    const uint  groupCount   = ( poolSize + SW_VFX_SIMULATE_THREAD_COUNT - 1u ) / SW_VFX_SIMULATE_THREAD_COUNT;
    const uint  aliveCount   = loadArgsWord( SW_VFX_ARGS_WORD_ALIVE );
    const uint  currentHalf  = loadArgsWord( SW_VFX_ARGS_WORD_HALF );
    const uint  droppedCount = loadArgsWord( SW_VFX_ARGS_WORD_DROPPED );
    const uint4 spawn        = loadParamRow( SW_VFX_PARAM_ROW_FIRST_STEP + stepIndex );
    const uint  createdCount = min( spawn.x, poolSize - aliveCount );
    // 모든 스레드가 위 값을 읽은 뒤에 스레드 0 이 고친다(아래 반복의 동기화가 이미 그렇지만 반복이 없는 경우를 위해 둔다).
    GroupMemoryBarrierWithGroupSync();

    uint running = 0u;
    for ( uint chunkFirst = 0u; chunkFirst < groupCount; chunkFirst += SW_VFX_SIMULATE_THREAD_COUNT )
    {
        const uint group  = chunkFirst + thread;
        const uint count  = group < groupCount ? loadArgsWord( SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) + group ) : 0u;
        s_arrScan[thread] = count;
        GroupMemoryBarrierWithGroupSync();
        inclusiveScanGroup( thread );
        if ( group < groupCount )
            storeArgsWord( SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) + group, running + s_arrScan[thread] - count );
        running += s_arrScan[SW_VFX_SIMULATE_THREAD_COUNT - 1u];
        GroupMemoryBarrierWithGroupSync();
    }
    if ( thread == 0u )
    {
        storeDrawArgs( header.w, running, header.z );
        storeArgsWord( SW_VFX_ARGS_WORD_SCRATCH_TOTAL, aliveCount + createdCount );
        storeArgsWord( SW_VFX_ARGS_WORD_ALIVE, running );
        storeArgsWord( SW_VFX_ARGS_WORD_HALF, 1u - currentHalf );
        storeArgsWord( SW_VFX_ARGS_WORD_DROPPED, droppedCount + spawn.x - createdCount );
    }
}

/** @brief 그룹의 슬롯에서 살아 있는 입자를 슬롯 순서대로 다른 반쪽의 시작 위치부터 씁니다(스캔이 반쪽을 이미 뒤집었다 - 원본은 뒤집기 전 반쪽). */
void passCompact( uint thread, uint group )
{
    const uint poolSize   = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint totalOld   = loadArgsWord( SW_VFX_ARGS_WORD_SCRATCH_TOTAL );
    const uint newHalf    = loadArgsWord( SW_VFX_ARGS_WORD_HALF );
    const uint offset     = loadArgsWord( SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) + group );
    const uint slot       = group * SW_VFX_SIMULATE_THREAD_COUNT + thread;
    const uint sourceBase = computeStateBase( 1u - newHalf, poolSize );
    const uint targetBase = computeStateBase( newHalf, poolSize );

    bool             bAlive   = false;
    VFXParticleState particle = makeEmptyParticle();
    if ( slot < totalOld )
    {
        particle = g_VFXStateRW[sourceBase + slot];
        bAlive   = particle._particleIndex.z != 0u;
    }
    s_arrScan[thread] = bAlive ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();
    inclusiveScanGroup( thread );
    if ( bAlive )
    {
        particle._particleIndex.z                                  = 0u;
        g_VFXStateRW[targetBase + offset + s_arrScan[thread] - 1u] = particle;
    }
    else if ( slot < totalOld )
    {
        // 죽은 입자의 칸을 스택에 돌려준다 — 생성이 꺼낸 뒤의 깊이(풀 - 압축 전 수) 위, 앞의 죽은 수(자리 - 앞의 산 수) 자리다. 그룹 하나 경로와 같은 순서다.
        storeArgsWord( deadSlotWord( poolSize - totalOld + slot - ( offset + s_arrScan[thread] ) ), particle._particleIndex.w );
    }
}

void passOutput( uint thread, uint group )
{
    const uint poolSize   = loadParamRow( SW_VFX_PARAM_ROW_HEADER ).x;
    const uint groupCount = ( poolSize + SW_VFX_SIMULATE_THREAD_COUNT - 1u ) / SW_VFX_SIMULATE_THREAD_COUNT;
    writeRenderOutput( group * SW_VFX_SIMULATE_THREAD_COUNT + thread, groupCount * SW_VFX_SIMULATE_THREAD_COUNT, poolSize, loadArgsWord( SW_VFX_ARGS_WORD_ALIVE ),
                       loadArgsWord( SW_VFX_ARGS_WORD_HALF ) );
}

SW_NUMTHREADS( SW_VFX_SIMULATE_THREAD_COUNT, 1, 1 )
void CSMain( uint3 groupThreadID : SV_GroupThreadID, uint3 groupID : SV_GroupID )
{
    const uint passType  = SW_ROOT( g_Root )._pass & ( ( 1u << SW_VFX_PASS_STEP_SHIFT ) - 1u );
    const uint stepIndex = SW_ROOT( g_Root )._pass >> SW_VFX_PASS_STEP_SHIFT;
    if ( passType == SW_VFX_PASS_BEGIN )
        passBegin( groupThreadID.x );
    else if ( passType == SW_VFX_PASS_INTEGRATE )
        passIntegrate( groupThreadID.x, groupID.x, stepIndex );
    else if ( passType == SW_VFX_PASS_SCAN )
        passScan( groupThreadID.x, stepIndex );
    else if ( passType == SW_VFX_PASS_COMPACT )
        passCompact( groupThreadID.x, groupID.x );
    else if ( passType == SW_VFX_PASS_OUTPUT )
        passOutput( groupThreadID.x, groupID.x );
    else if ( passType == SW_VFX_PASS_GRID_CLEAR )
        passGridClear( groupThreadID.x, groupID.x );
    else if ( passType == SW_VFX_PASS_GRID_LINK )
        passGridLink( groupThreadID.x, groupID.x );
    else if ( passType == SW_VFX_PASS_GRID_ORDER )
        passGridOrder( groupThreadID.x, groupID.x );
    else if ( passType == SW_VFX_PASS_BOIDS )
        passBoids( groupThreadID.x, groupID.x );
    else
        simulateSingleGroup( groupThreadID.x );
}
