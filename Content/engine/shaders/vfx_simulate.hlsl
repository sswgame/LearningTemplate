#define SW_RW_SLOT0_GL_FORMAT "r32f" // 슬롯 0 은 R32F 깊이 히스토리다 — GL 은 묶은 포맷과 선언 포맷이 같아야 읽는다
#include "binding.hlsli"
#include "light_data.hlsli"
#include "vfx_simulate.hlsli"

/**
 * vfx_simulate.hlsl — 입자 시뮬레이션의 GPU 쪽 (컴퓨트). CPU `VFXCPUSimulation` 과 같은 모듈 의미로 돌린다(언리얼 Niagara GPU Compute Sim).
 *
 * 그룹 하나 = 방출기 하나(디스패치 하나). 디스패치 하나가 이번 프레임의 단계를 차례로 돌고, 단계 하나는 CPU 와 같은 순서다.
 *   1) 생성 — 일정(C++ VFXEmitterClock 이 정한 단계마다의 수와 첫 번호)대로 풀 한도까지 살아 있는 끝에 붙인다. 버린 수는 인자 버퍼에 쌓는다.
 *      난수는 CPU 와 같은 splitmix64 수열이다(64 비트 정수가 없는 SM5 를 위해 uint2 로 흉내 낸다 — x 가 아래 32 비트).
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
 * (C++ `IRHIResourceFactory::isValidBufferDesc`). 입자 상태와 렌더 입력은 따로 둔 구조 버퍼라 복사 단계가 필요 없다.
 *
 * 파티클 라이트(VFXLightDef, VFXGPULights.md L3): 렌더 입력을 쓸 때 같은 입자로 라이트 버퍼(씬 라이트 목록과 같은 버퍼 — 라이트 그리드 생산자 light_grid.hlsl 이 이어서 읽는다)의
 * GPU 구간에 점광을 쓴다. 방출기가 받은 슬롯 범위(SW_VFX_PARAM_ROW_LIGHT)의 슬롯 i 는 살아 있는 입자 i 의 빛이고(앞의 슬롯 수 개 — CPU 방출기와 같은 규칙), 입자가 모자란 슬롯은
 * 반경 0 의 죽은 점광을 쓴다(그리드에 들지 않는다 — 지난 프레임의 빛이 남지 않는다). 색은 입자 색(rgb), 세기는 방출기 세기 × 입자 알파, 반경은 C++ 가 방출기 배율을 곱해 올린다.
 *
 * 바인딩 계약: 읽기 t0 매개변수(g_VFXParams), 쓰기 u0 입자 상태(풀 크기 × 2 — 두 반쪽), u1 렌더 입력(풀 크기), u2 간접 인자, u3 라이트 버퍼(라이트를 쓰는 방출기만 건다),
 * 깊이 히스토리는 RW 텍스처 슬롯 0(SW_SLOT_COMPUTE_TEXUAV0, 네이티브는 bindless 번호). 루트 상수 g_VFXParamBase · g_VFXPass. C++: VFXGPUSimulation::recordDispatches — 방출기마다 풀이 작으면 dispatchCompute( 1, 1, 1 ) 하나, 크면 패스마다 하나.
 *
 * 두 경로(같은 PSO - 루트 상수 g_VFXPass 가 고른다. 결과는 같다): 풀이 SW_VFX_MULTI_GROUP_MIN_POOL 보다 작으면 위 그대로 그룹 하나가 한 디스패치로 모든 단계를 돈다(SW_VFX_PASS_SINGLE).
 * 크면 단계마다 디스패치 셋 + 앞뒤 하나다(언리얼 Niagara GPU 의 입자 압축 · 유니티 VFX Graph 의 dead list 와 같은 선 - 그룹마다 생존 수를 세고 접두사 합으로 시작 위치를 받아 쓴다):
 *   BEGIN(그룹 1) 재생 시작이면 수를 지운다 -> 단계마다 [INTEGRATE(그룹 = 풀 / 256 올림) -> SCAN(그룹 1) -> COMPACT(그룹 = 풀 / 256 올림)] -> OUTPUT(렌더 입력 · 라이트).
 *   INTEGRATE: 슬롯 하나가 스레드 하나다. 살아 있던 슬롯은 원본 반쪽에서 읽고, 새 슬롯(살아 있는 수 이후)은 같은 난수 수열(입자 번호 + 씨앗)로 바로 만든다 - 생성 결과를 메모리에 쓰고 다시 읽는
 *     것과 값이 같고 그룹 사이 동기화가 필요 없다. 적분한 상태를 같은 슬롯에 되쓰고 생존 여부를 `_particleIndex.z` 에 남기며 그룹의 생존 수를 간접 인자 버퍼 단어(SW_VFX_ARGS_WORD_GROUP_FIRST( 풀 ) + 그룹)에 쓴다.
 *   SCAN: 그룹 수를 256 개씩 접두사 합(그룹 번호 순)해 단어를 시작 위치로 덮고, 살아 있는 수 · 반쪽 · 버린 수 · 간접 인자를 단계마다 갱신한다(압축 전 수는 SCRATCH_TOTAL).
 *   COMPACT: 그룹이 자기 슬롯에서 살아 있는 것을 슬롯 순서(= 원래 인덱스 순서, 안정)로 다른 반쪽의 시작 위치부터 쓴다. 한 단계의 입자 값 · 순서가 그룹 하나 경로와 같다.
 * 디스패치 사이는 C++ 가 UAV 장벽을 둔다(VFXGPUSimulation::recordDispatches). 간접 인자는 RAW UAV 라 Load/Store 단어 주소 그대로다.
 */

/** @brief 입자 하나의 시뮬레이션 상태입니다(float4 SW_VFX_STATE_FLOAT4_COUNT 개 — C++ 는 크기만 안다). */
struct VFXParticleState
{
    float4 _positionAge;      // xyz 시뮬레이션 공간 위치, w 나이(초)
    float4 _velocityLifetime; // xyz 속도, w 수명(초)
    uint4  _particleIndex;    // xy 입자 번호(64 비트, x 가 아래), z 다중 그룹의 생존 표시, w 인스턴스 칸(빈 칸 스택에서 꺼냈다)
    float4 _rotation;         // x 태어날 때의 각, y 각속도(그릴 때의 각은 x + y × 나이 — CPU VFXCPUSimulation 과 같다), zw 비어 있음
};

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
SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_VFXArgsRW, 2 );
SW_DECLARE_RW_STRUCTURED_BUFFER( LightData, g_VFXLightsRW, 3 );

SW_ROOT_CONSTANTS_BEGIN
{
    uint g_VFXParamBase; // 이 방출기 매개변수 구간의 첫 행
    uint g_VFXPass;      // 패스 번호 | ( 단계 번호 << SW_VFX_PASS_STEP_SHIFT ) - SW_VFX_PASS_*
};
SW_ROOT_CONSTANTS_END

groupshared uint s_arrScan[SW_VFX_SIMULATE_THREAD_COUNT];

uint loadArgsWord( uint word )
{
    return g_VFXArgsRW.Load( word * 4u );
}

void storeArgsWord( uint word, uint value )
{
    g_VFXArgsRW.Store( word * 4u, value );
}

/** @brief 빈 인스턴스 칸 스택의 @p index 번째 단어입니다(인자 버퍼 안). */
uint deadSlotWord( uint index )
{
    return SW_VFX_ARGS_WORD_DEAD_FIRST + index;
}

/** @brief 재생 시작 — 빈 칸 스택을 모든 칸으로 채웁니다. 꼭대기(끝)가 0 번이라 작은 칸부터 나간다(CPU VFXCPUSimulation 과 같다). */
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

uint4 loadParamRow( uint row )
{
    return g_VFXParams[SW_ROOT( g_VFXParamBase ) + row];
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
// 64 비트 정수 흉내(uint2, x = 아래 32 비트) — C++ HashUtil::combine · mix64 · splitMix64Next 와 같은 식.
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

/** @brief 수열의 다음 값을 [0, 1) 로 돌려줍니다 — 위 24 비트(C++ VFXCPUSimulationInternal::nextUnitFloat 와 같다). */
float nextUnitFloat( inout uint2 inoutState, uint2 goldenRatio )
{
    inoutState        = addUint64( inoutState, goldenRatio );
    const uint2 mixed = mixUint64( inoutState );
    return (float)( mixed.y >> 8u ) / 16777216.0f;
}

/** @brief HashUtil::combine( seed, value ) — seed ^ ( value + 황금비 + ( seed << 6 ) + ( seed >> 2 ) ). */
uint2 combineUint64( uint2 seed, uint2 value, uint2 goldenRatio )
{
    const uint2 shiftedLeft  = uint2( seed.x << 6u, ( seed.y << 6u ) | ( seed.x >> 26u ) );
    const uint2 shiftedRight = uint2( ( seed.x >> 2u ) | ( seed.y << 30u ), seed.y >> 2u );
    return seed ^ addUint64( addUint64( addUint64( value, goldenRatio ), shiftedLeft ), shiftedRight );
}

float lerpFloat( float from, float to, float ratio )
{
    return from + ( to - from ) * ratio;
}

// ------------------------------------------------------------------------------
// 수명 커브 — C++ FloatCurve::evaluate 와 같은 식(양 끝은 끝 키 값, 구간은 상수 · 직선 · 에르미트).
// 이른 반환 없이 끝에서 한 번에 고른다 — 이른 반환 판은 DXC -O3 SPIR-V(spirv-opt --simplify-instructions 를 거친 것)에서 Vulkan · GL 이
// 첫 키 값을 냈다(DXIL · -Od SPIR-V 는 맞음, VFX.md V5). RenderPassGPUTest.CPUAndGPUParticleSimulationsDrawTheSameImage 가 지킨다.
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
    const float  ratio2   = ratio * ratio;
    const float  ratio3   = ratio2 * ratio;
    const float  h00      = 2.0f * ratio3 - 3.0f * ratio2 + 1.0f;
    const float  h10      = ratio3 - 2.0f * ratio2 + ratio;
    const float  h01      = -2.0f * ratio3 + 3.0f * ratio2;
    const float  h11      = ratio3 - ratio2;
    const float  hermite  = h00 * fromKey.y + h10 * span * fromKey.w + h01 * toKey.y + h11 * span * toKey.z;
    const float  lerped   = fromKey.y + ( toKey.y - fromKey.y ) * ratio;
    float        value    = fromMode.y != 0u ? lerped : hermite;
    value                 = ( fromMode.x != 0u || span <= 0.0f ) ? fromKey.y : value;
    value                 = time >= lastKey.x ? lastKey.y : value;
    value                 = ( keyCount == 1u || time <= firstKey.x ) ? firstKey.y : value;
    return value;
}

/** @brief 길이가 0 이면 0 인 정규화입니다(C++ float3::normalize 와 같다 — HLSL normalize 는 0 에서 NaN 이다). */
float3 normalizeOrZero( float3 value )
{
    const float lengthSquared = dot( value, value );
    return lengthSquared > 0.0f ? value * rsqrt( lengthSquared ) : float3( 0.0f, 0.0f, 0.0f );
}

/** @brief 안쪽 비율 @p inner 부터 바깥까지 부피가 고르게 차는 거리 비율입니다(C++ VFXEffectDefInternal::computeRadiusRatio 와 같다). */
float computeRadiusRatio( float inner, float unit, float power )
{
    return pow( lerpFloat( pow( inner, power ), 1.0f, unit ), 1.0f / power );
}

/** @brief 생성 모양의 방출기 공간 자리와 바깥쪽 방향입니다(C++ VFXSpawnShapeDef::computeOffset 과 같은 식). */
float3 computeSpawnOffset( float u0, float u1, float u2, out float3 outDirection )
{
    const float4 shapeRow  = asfloat( loadParamRow( SW_VFX_PARAM_ROW_SPAWN_SHAPE ) );
    const uint   shapeType = asuint( shapeRow.w );
    const float4 radiusRow = asfloat( loadParamRow( SW_VFX_PARAM_ROW_SPAWN_RADIUS ) );
    const float  inner     = 1.0f - radiusRow.y;
    const float  angle     = kTwoPi * ( shapeType == SW_VFX_SPAWN_SHAPE_CIRCLE ? u0 : u1 );
    float3       offset    = float3( lerpFloat( -shapeRow.x, shapeRow.x, u0 ), lerpFloat( -shapeRow.y, shapeRow.y, u1 ), lerpFloat( -shapeRow.z, shapeRow.z, u2 ) );
    outDirection           = normalizeOrZero( offset );
    if ( shapeType == SW_VFX_SPAWN_SHAPE_SPHERE || shapeType == SW_VFX_SPAWN_SHAPE_CONE )
    {
        // 구는 높이를, 원뿔은 축과의 각의 코사인을 고르게 뽑는다(띠의 넓이가 그 값에 비례해 겉면이 고르게 찬다).
        const float height = shapeType == SW_VFX_SPAWN_SHAPE_SPHERE ? 1.0f - 2.0f * u0 : lerpFloat( 1.0f, cos( radiusRow.z ), u0 );
        const float ring   = sqrt( max( 0.0f, 1.0f - height * height ) );
        outDirection       = float3( ring * cos( angle ), height, ring * sin( angle ) );
        offset             = outDirection * ( radiusRow.x * computeRadiusRatio( inner, u2, 3.0f ) );
    }
    else if ( shapeType == SW_VFX_SPAWN_SHAPE_CIRCLE )
    {
        outDirection = float3( cos( angle ), 0.0f, sin( angle ) );
        offset       = outDirection * ( radiusRow.x * computeRadiusRatio( inner, u1, 2.0f ) );
    }
    return offset;
}

// ------------------------------------------------------------------------------
// 컬 노이즈 난류 — C++ VFXForceDef::computeTurbulence 와 같은 식(정수 격자 해시 → 값 노이즈의 해석 미분 → 세 채널의 컬).
// ------------------------------------------------------------------------------
/** @brief 격자 칸 · 채널의 값 노이즈 높이입니다([-1, 1)) — C++ VFXForceDef::hashLatticeValue 와 비트까지 같다. */
float hashLatticeValue( int3 cell, uint channel )
{
    const uint3 bits = asuint( cell );
    uint        hash = ( bits.x * 0x8DA6B343u ) ^ ( bits.y * 0xD8163841u ) ^ ( bits.z * 0xCB1AB31Fu ) ^ ( channel * 0x165667B1u );
    hash ^= hash >> 16u;
    hash *= 0x7FEB352Du;
    hash ^= hash >> 15u;
    hash *= 0x846CA68Bu;
    hash ^= hash >> 16u;
    return (float)( hash >> 8u ) * ( 2.0f / 16777216.0f ) - 1.0f;
}

float3 sampleNoiseGradient( float3 position, uint channel )
{
    const float3 cellFloor = floor( position );
    const int3   cell      = int3( cellFloor );
    const float3 fraction  = position - cellFloor;
    const float3 fade      = fraction * fraction * ( 3.0f - 2.0f * fraction );
    const float3 slope     = 6.0f * fraction * ( 1.0f - fraction );
    const float  a         = hashLatticeValue( cell, channel );
    const float  b         = hashLatticeValue( cell + int3( 1, 0, 0 ), channel );
    const float  c         = hashLatticeValue( cell + int3( 0, 1, 0 ), channel );
    const float  d         = hashLatticeValue( cell + int3( 1, 1, 0 ), channel );
    const float  e         = hashLatticeValue( cell + int3( 0, 0, 1 ), channel );
    const float  f         = hashLatticeValue( cell + int3( 1, 0, 1 ), channel );
    const float  g         = hashLatticeValue( cell + int3( 0, 1, 1 ), channel );
    const float  h         = hashLatticeValue( cell + int3( 1, 1, 1 ), channel );
    const float  k1        = b - a;
    const float  k2        = c - a;
    const float  k3        = e - a;
    const float  k4        = a - b - c + d;
    const float  k5        = a - c - e + g;
    const float  k6        = a - b - e + f;
    const float  k7        = -a + b + c - d + e - f - g + h;
    return slope * float3( k1 + k4 * fade.y + k6 * fade.z + k7 * fade.y * fade.z, k2 + k5 * fade.z + k4 * fade.x + k7 * fade.z * fade.x, k3 + k6 * fade.x + k5 * fade.y + k7 * fade.x * fade.y );
}

/** @brief 시뮬레이션 공간 @p position 의 난류 가속입니다. 세기가 0 이면 0 이다. */
float3 computeTurbulence( float3 position, float4 force )
{
    float3 acceleration = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( force.y > 0.0f )
    {
        const float3 samplePoint = position * force.z;
        const float3 gradient0   = sampleNoiseGradient( samplePoint, 0u );
        const float3 gradient1   = sampleNoiseGradient( samplePoint, 1u );
        const float3 gradient2   = sampleNoiseGradient( samplePoint, 2u );
        acceleration             = float3( gradient2.y - gradient1.z, gradient0.z - gradient2.x, gradient1.x - gradient0.y ) * force.y;
    }
    return acceleration;
}

/**
 * @brief 입자 번호 @p particleIndex 의 처음 상태입니다. 수명 → 속도 x → y → z → 생성 모양 셋 → 각 → 각속도 순으로 난수를 하나씩 쓴다(CPU 와 같은 순서).
 * @details 모양은 늘 난수 셋을 쓴다. 원판이 하나를 버려도 회전의 수열이 모양에 따라 바뀌지 않는다.
 */
VFXParticleState makeParticle( uint2 particleIndex )
{
    const uint4  seedRow     = loadParamRow( SW_VFX_PARAM_ROW_SEED );
    const float4 velocityMin = asfloat( loadParamRow( SW_VFX_PARAM_ROW_VELOCITY_MIN ) );
    const float4 velocityMax = asfloat( loadParamRow( SW_VFX_PARAM_ROW_VELOCITY_MAX ) );
    uint2        state       = combineUint64( seedRow.xy, particleIndex, seedRow.zw );

    VFXParticleState particle;
    particle._velocityLifetime.w = lerpFloat( velocityMin.w, velocityMax.w, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.x = lerpFloat( velocityMin.x, velocityMax.x, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.y = lerpFloat( velocityMin.y, velocityMax.y, nextUnitFloat( state, seedRow.zw ) );
    particle._velocityLifetime.z = lerpFloat( velocityMin.z, velocityMax.z, nextUnitFloat( state, seedRow.zw ) );
    const float shapeU0          = nextUnitFloat( state, seedRow.zw );
    const float shapeU1          = nextUnitFloat( state, seedRow.zw );
    const float shapeU2          = nextUnitFloat( state, seedRow.zw );
    float3      outward;
    particle._positionAge = float4( computeSpawnOffset( shapeU0, shapeU1, shapeU2, outward ), 0.0f );
    particle._velocityLifetime.xyz += outward * asfloat( loadParamRow( SW_VFX_PARAM_ROW_SPAWN_RADIUS ).w );
    const float4 rotation   = asfloat( loadParamRow( SW_VFX_PARAM_ROW_ROTATION ) );
    particle._rotation      = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._rotation.x    = lerpFloat( rotation.x, rotation.y, nextUnitFloat( state, seedRow.zw ) );
    particle._rotation.y    = lerpFloat( rotation.z, rotation.w, nextUnitFloat( state, seedRow.zw ) );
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
 * @details 튀기는 CPU 와 같은 식이다 — 법선 성분을 반발 계수만큼 뒤집고 접선 성분을 마찰만큼 줄인다. 면에서 멀어지는 중이면 튀기지 않는다(같은 면에 다시 걸린다).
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
    const int2   stepX     = int2( texel.x + 1 < int( info.x ) ? 1 : -1, 0 );
    const int2   stepY     = int2( 0, texel.y + 1 < int( info.y ) ? 1 : -1 );
    const float3 alongX    = ( computeDepthWorldPoint( texel + stepX, size, info.z ) - surface ) * float( stepX.x );
    const float3 alongY    = ( computeDepthWorldPoint( texel + stepY, size, info.z ) - surface ) * float( stepY.y );
    float3       normal    = cross( alongX, alongY );
    const float  normalLen = length( normal );
    if ( normalLen <= 1e-8f )
        return; // 기울기가 없다(깊이가 같은 텍셀) — 면을 정할 수 없다
    normal /= normalLen;
    if ( dot( normal, eyeRow.xyz - surface ) < 0.0f )
        normal = -normal;

    float3      velocity    = transformVector( SW_VFX_PARAM_ROW_WORLD, inoutParticle._velocityLifetime.xyz );
    const float normalSpeed = dot( velocity, normal );
    if ( normalSpeed >= 0.0f )
        return; // 이미 면에서 멀어진다
    const float3 normalPart             = normal * normalSpeed;
    const float3 tangentPart            = velocity - normalPart;
    velocity                            = tangentPart * ( 1.0f - collision.y ) - normalPart * collision.x;
    const float3 bouncedWorld           = surface + normal * collision.z;
    inoutParticle._positionAge.xyz      = transformPoint4( SW_VFX_PARAM_ROW_INVERSE_WORLD, bouncedWorld ).xyz;
    inoutParticle._velocityLifetime.xyz = transformVector( SW_VFX_PARAM_ROW_INVERSE_WORLD, velocity );
}

/** @brief 입자 하나의 한 단계(중력 · 난류 · 항력 · 속도 · 나이 · 깊이 충돌)와 생존 판정입니다. 두 경로가 같이 쓴다(CPU VFXCPUSimulation::integrateStep 과 같은 순서). */
bool integrateParticle( inout VFXParticleState inoutParticle, float4 gravity, uint flags, bool bCollideDepth )
{
    const float4 force = asfloat( loadParamRow( SW_VFX_PARAM_ROW_FORCE ) );
    inoutParticle._velocityLifetime.xyz += gravity.xyz * gravity.w;
    inoutParticle._velocityLifetime.xyz += computeTurbulence( inoutParticle._positionAge.xyz, force ) * gravity.w;
    inoutParticle._velocityLifetime.xyz *= max( 0.0f, 1.0f - force.x * gravity.w );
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
 * @brief 렌더 입력 · 파티클 라이트를 씁니다 — 크기 · 색은 수명 비율의 커브다(CPU VFXCPUSimulation::writeParticles 와 같다).
 * @param firstIndex 이 스레드의 첫 출력 번호, @p stride 다음 번호까지의 간격(그룹 하나 경로는 스레드 수, 다중 그룹은 그룹 수 x 스레드 수).
 * @details 파티클 라이트 - 슬롯 i 는 입자 i 의 빛이라 같은 반복에서 쓴다(슬롯 수가 살아 있는 수보다 크면 남는 슬롯은 죽은 빛). 슬롯 수 0 이면 반복 범위가 살아 있는 수 그대로다.
 */
void writeRenderOutput( uint firstIndex, uint stride, uint poolSize, uint aliveCount, uint currentHalf )
{
    const uint4 curveSizeRed   = loadParamRow( SW_VFX_PARAM_ROW_CURVE_SIZE_RED );
    const uint4 curveGreenBlue = loadParamRow( SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE );
    const uint4 curveAlpha     = loadParamRow( SW_VFX_PARAM_ROW_CURVE_ALPHA );
    const uint  currentBase    = currentHalf * poolSize;
    const uint4 lightRow       = loadParamRow( SW_VFX_PARAM_ROW_LIGHT );
    const uint  lightCount     = lightRow.y;
    const uint  outputCount    = max( aliveCount, lightCount );
    // 사용자 파라미터 — 커브가 낸 색 · 크기에 곱한다(VFXCPUSimulation::writeParticles 와 같은 식). 시뮬레이션 상태에는 들어가지 않는다.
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
            const VFXParticleState particle  = g_VFXStateRW[currentBase + outputIndex];
            const float            lifeRatio = particle._positionAge.w / particle._velocityLifetime.w;
            output._positionSize             = float4( particle._positionAge.xyz, evaluateCurve( curveSizeRed.x, curveSizeRed.y, lifeRatio ) * userSizeScale );
            output._color                    = float4( evaluateCurve( curveSizeRed.z, curveSizeRed.w, lifeRatio ), evaluateCurve( curveGreenBlue.x, curveGreenBlue.y, lifeRatio ),
                                                       evaluateCurve( curveGreenBlue.z, curveGreenBlue.w, lifeRatio ), evaluateCurve( curveAlpha.x, curveAlpha.y, lifeRatio ) ) *
                            userTint;
            output._rotationLife          = float4( particle._rotation.x + particle._rotation.y * particle._positionAge.w, lifeRatio, 0.0f, 0.0f );
            output._velocity              = float4( particle._velocityLifetime.xyz, 0.0f );
            g_VFXParticlesRW[outputIndex] = output;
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
        const uint  sourceBase   = currentHalf * poolSize;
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
        const uint targetBase = ( 1u - currentHalf ) * poolSize;
        const uint deadBase   = poolSize - totalCount; // 생성이 꺼낸 뒤의 스택 깊이 — 죽은 입자는 그 위에 죽은 차례로 돌려준다
        uint       written    = 0u;
#if defined( DX11 ) || defined( WEBGPU )
        // FXC(cs_5_0, X3663)와 WGSL(균일 제어 흐름 규칙)은 UAV 에서 읽은 수(살아 있는 수)로 끝나는 반복 안의 동기화를 받지 않는다 - 풀 전체(매개변수 SRV 의 값)를 돌고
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
    const uint   sourceBase    = currentHalf * poolSize;

    bool bAlive = false;
    if ( slot < totalCount )
    {
        VFXParticleState particle;
        if ( slot < aliveCount )
        {
            particle = g_VFXStateRW[sourceBase + slot];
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
    const uint sourceBase = ( 1u - newHalf ) * poolSize;
    const uint targetBase = newHalf * poolSize;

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
void CSMain( uint3 groupThreadID : SV_GroupThreadID, uint3 groupId : SV_GroupID )
{
    const uint passKind  = SW_ROOT( g_VFXPass ) & ( ( 1u << SW_VFX_PASS_STEP_SHIFT ) - 1u );
    const uint stepIndex = SW_ROOT( g_VFXPass ) >> SW_VFX_PASS_STEP_SHIFT;
    if ( passKind == SW_VFX_PASS_BEGIN )
        passBegin( groupThreadID.x );
    else if ( passKind == SW_VFX_PASS_INTEGRATE )
        passIntegrate( groupThreadID.x, groupId.x, stepIndex );
    else if ( passKind == SW_VFX_PASS_SCAN )
        passScan( groupThreadID.x, stepIndex );
    else if ( passKind == SW_VFX_PASS_COMPACT )
        passCompact( groupThreadID.x, groupId.x );
    else if ( passKind == SW_VFX_PASS_OUTPUT )
        passOutput( groupThreadID.x, groupId.x );
    else
        simulateSingleGroup( groupThreadID.x );
}
