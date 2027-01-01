/**
 * gpu_message.hlsli — 셰이더 메시지 채널: 출력 · 로그 · assert (언리얼 ShaderPrint · ShaderDebug, 유니티 셰이더 printf 와 같은 자리).
 *
 * 셰이더가 (메시지 번호, 호출한 곳, 인자 넷)을 UAV 링에 원자적으로 적는다. CPU 가 몇 프레임 뒤 비동기 되읽기로 읽어 번호의 글로 풀어 로그로 낸다
 * (C++: Source/Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h `GPUMessageChannel`). 버퍼 배치는 gpu_message_ids.h.
 *
 * 글은 셰이더에 그대로 쓴다. HLSL 에는 문자열 형식이 없어 매크로가 글을 `SW_GPU_TEXT_ID( 심각도, "글" )` 로 펼치고, 셰이더 컴파일이 전처리한 글에서 그 자리를 번호로 바꾼다
 * (C++ `ShaderMessageText`). 글을 따로 등록하지 않는다. 서식은 %f(실수) · %d(정수) · %u(부호 없는 정수) · %x(16 진) · %% 이고 최대 네 자리다. 틀린 서식은 컴파일 오류다.
 *
 * 쓰는 법(어느 패스의 어느 단계든, 슬롯 u7. 진입점 처음에 아래 넷 가운데 단계에 맞는 것 하나로 문맥 변수 message 를 만든다):
 *   #include "gpu/gpu_message.hlsli"                              // common.hlsli(또는 binding.hlsli) 뒤
 *   SW_GPU_MESSAGE_THREAD( message, dispatchThreadID.x );         // 컴퓨트: 기록의 스레드(`gpu.thread n` 선택과 비교하는 값)
 *   SW_GPU_MESSAGE_PIXEL( message, input._position );             // 픽셀: SV_Position 의 정수 좌표(`gpu.inspect x y` 선택과 비교하는 값)
 *   SW_GPU_MESSAGE_VERTEX( message, vertexID );                   // 정점: SV_VertexID(`gpu.vertex n` 선택과 비교하는 값)
 *   SW_GPU_MESSAGE_PRIMITIVE( message, primitiveID );             // 지오메트리 · 헐 · 도메인: SV_PrimitiveID(`gpu.primitive n` 선택과 비교하는 값)
 *   SW_GPU_PRINT_TEXT( message, "roughness = %f", roughness );    // 고른 픽셀 · 스레드 · 정점 · 프리미티브만 적는다. 값은 스칼라나 벡터(float3 이면 서식 자리 셋)
 *   SW_GPU_PRINT_TEXT( message, "layer %u weight %f", SW_GPU_MESSAGE_ARGS( layer, weight, 0u, 0u ) ); // 형식이 섞인 값 넷
 *   SW_GPU_LOG( message, "level %u", level );                     // 누구든 적되 글당 프레임 예산(`-gv_gpuMessageLogBudget`)까지만
 *   SW_GPU_ASSERT( message, level < levelCount, "level %u is out of range", level ); // 틀리면 오류로 적는다
 *   SW_GPU_WARN( message, GPUMessage::isFinite( w ), "w %f is not finite", w );      // 틀리면 경고로 적는다(그 자리에서 되돌릴 수 있는 입력)
 *   SW_GPU_CHECKS_BEGIN( checks, message )                        // 미뤄 적는 검사 묶음을 연다(블록 `{` 를 연다)
 *       helper( ..., checks );                                    // 도우미는 `inout GPUMessageChecks checks` 를 받는다
 *       SW_GPU_CHECK( checks, i < count, "index %u is out of range", i ); // 틀리면 묶음에서 처음 틀린 것만 기억한다(읽기 도우미 · 루프 안처럼 펼쳐지는 자리)
 *   SW_GPU_CHECKS_END( checks )                                   // 기억한 첫 실패를 한 번 적고 블록을 닫는다
 *
 * 누가 적는지(GPUMessageContext)와 미룬 검사(GPUMessageChecks)는 진입점이 만든 지역 값이고 도우미는 인자로 받는다. 정적 전역으로 나르면 진입점이 여럿인 파일에서
 * 문맥을 세우지 않은 진입점도 컴파일되고 조용히 NO_COORD 로 적힌다.
 *
 * SW_GPU_ASSERT 는 자리마다 원자 증가와 기록 쓰기를 펼친다. 인라인되는 읽기 도우미에 두면 부르는 자리 수만큼 셰이더가 커져 드라이버 컴파일이 멎는다
 * (dzn: mesh_modifier 의 원소 읽기 assert 23 자리가 메시지 변형 컴파일을 몇 분 넘게 붙잡았다). 그래서 그런 자리는 SW_GPU_CHECK 로 모으고 쓰기는 묶음 끝 한 곳에서 한다.
 * 언리얼 ShaderPrint 도 쓰기 자리를 줄이려 셰이더마다 출력 지점을 한정한다. BEGIN 과 END 는 블록 괄호의 짝이라 END 를 빠뜨리면 컴파일되지 않고,
 * checks 는 그 블록 안에만 있어 블록 밖에서 검사를 기억할 수 없다. 블록 안에서 return 하면 기억한 검사가 버려지므로 묶음 안에는 return 을 두지 않는다.
 *
 * 정점 · 헐 · 도메인 · 지오메트리 단계의 쓰기는 장치 능력이다(`RHICapabilities::_bVertexPipelineShaderWrites`). 없는 장치에서는 그 단계만 메시지 없는 변형으로 컴파일하고(`RHIShaderRequest`)
 * 채널이 켜질 때 경고로 알린다. WebGPU 는 명세가 정점 단계의 쓰기를 막는다. 인덱스 그리기의 정점 번호는 인덱스 값이고, 같은 정점이 정점 캐시를 벗어나면 두 번 이상 적힌다.
 * 번호는 드로우마다 0 부터 다시 센다 — 여러 드로우 가운데 하나를 고르려면 인스턴스나 오브젝트 번호를 인자로 찍는다.
 *
 * 픽셀 셰이더가 UAV 를 쓰면 이른 깊이 검사가 꺼진다. 메시지를 쓰는 불투명 패스에서는 가려질 픽셀도 한 줄을 적는다(같은 픽셀의 줄이 여럿이면 그중 하나가 화면의 것이다).
 *
 * **퍼뮤테이션이다.** `-gv_gpuMessages` 를 켜면 모든 패스의 셰이더에 `SW_GPU_MESSAGES_ENABLED` 가 붙고(`RenderPassTypeInfo::selectShader`), 그때만 버퍼를 선언하고 기록을 낸다.
 * 아니면 기록 매크로가 비어 글도 코드도 바인딩(u7)도 없다. Shipping 은 그 define 을 붙이지 않는다(`GPUMessageChannel::isRequested`). 조건 · 인자 식도 평가하지 않으므로
 * 부작용 있는 식을 넣지 않는다. 문맥 값과 그 인자는 두 구성 모두 있지만 메시지 변형이 아니면 읽는 곳이 없어 컴파일러가 지운다(셰이더 함수는 모두 인라인된다).
 */

#ifndef SW_ENGINE_GPUMESSAGE_HLSLI
#define SW_ENGINE_GPUMESSAGE_HLSLI

#include "shared/gpu/gpu_message_ids.h"

/** @brief 기록을 내는 호출(픽셀 · 스레드 · 정점 · 프리미티브)입니다. 진입점이 단계에 맞는 SW_GPU_MESSAGE_<종류> 매크로로 만든다. */
struct GPUMessageContext
{
    uint _x; // 픽셀 x 또는 디스패치 스레드 · 정점 · 프리미티브 번호
    uint _y; // 픽셀 y 또는 번호의 종류(SW_GPU_MESSAGE_NO_COORD = 스레드 · SW_GPU_MESSAGE_Y_VERTEX · SW_GPU_MESSAGE_Y_PRIMITIVE)

    static GPUMessageContext forThread( uint thread );
    static GPUMessageContext forPixel( float4 svPosition );
    static GPUMessageContext forVertex( uint vertexID );
    static GPUMessageContext forPrimitive( uint primitiveID );
};

static GPUMessageContext GPUMessageContext::forThread( uint thread )
{
    GPUMessageContext context;
    context._x = thread;
    context._y = SW_GPU_MESSAGE_NO_COORD;
    return context;
}

static GPUMessageContext GPUMessageContext::forPixel( float4 svPosition )
{
    GPUMessageContext context;
    context._x = (uint)svPosition.x;
    context._y = (uint)svPosition.y;
    return context;
}

static GPUMessageContext GPUMessageContext::forVertex( uint vertexID )
{
    GPUMessageContext context;
    context._x = vertexID;
    context._y = SW_GPU_MESSAGE_Y_VERTEX;
    return context;
}

static GPUMessageContext GPUMessageContext::forPrimitive( uint primitiveID )
{
    GPUMessageContext context;
    context._x = primitiveID;
    context._y = SW_GPU_MESSAGE_Y_PRIMITIVE;
    return context;
}

/** @brief SW_GPU_CHECKS_BEGIN · END 묶음 안에서 처음 틀린 SW_GPU_CHECK 입니다. */
struct GPUMessageChecks
{
    GPUMessageContext _context;
    uint              _id;    // 처음 틀린 검사의 번호(0 = 없음, 심각도가 1 부터라 번호는 0 이 아니다)
    uint              _value; // 그 검사의 값

    static GPUMessageChecks start( GPUMessageContext context );
};

static GPUMessageChecks GPUMessageChecks::start( GPUMessageContext context )
{
    GPUMessageChecks checks;
    checks._context = context;
    checks._id      = 0u;
    checks._value   = 0u;
    return checks;
}

#define SW_GPU_MESSAGE_THREAD( message, thread )         const GPUMessageContext message = GPUMessageContext::forThread( thread )
#define SW_GPU_MESSAGE_PIXEL( message, svPosition )      const GPUMessageContext message = GPUMessageContext::forPixel( svPosition )
#define SW_GPU_MESSAGE_VERTEX( message, vertexID )       const GPUMessageContext message = GPUMessageContext::forVertex( vertexID )
#define SW_GPU_MESSAGE_PRIMITIVE( message, primitiveID ) const GPUMessageContext message = GPUMessageContext::forPrimitive( primitiveID )

#if defined( SW_GPU_MESSAGES_ENABLED )

    // DX11 11_1 장치의 그래픽스 단계에만 붙는다(`RHIShaderRequest::resolveGraphics`). 까닭은 binding_slots.h 3 절.
    #if defined( SW_GPU_MESSAGES_BEHIND_TARGETS )
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_GPUMessageRW, SW_SLOT_GPU_MESSAGE_UAV_BEHIND_TARGETS );
    #else
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_GPUMessageRW, SW_SLOT_GPU_MESSAGE_UAV );
    #endif

struct GPUMessage
{
    static uint  toBits( uint value );
    static uint  toBits( int value );
    static uint  toBits( float value );
    static uint  toBits( bool value );
    static uint4 toArgs( uint value );
    static uint4 toArgs( uint2 value );
    static uint4 toArgs( uint3 value );
    static uint4 toArgs( uint4 value );
    static uint4 toArgs( int value );
    static uint4 toArgs( int2 value );
    static uint4 toArgs( int3 value );
    static uint4 toArgs( int4 value );
    static uint4 toArgs( float value );
    static uint4 toArgs( float2 value );
    static uint4 toArgs( float3 value );
    static uint4 toArgs( float4 value );
    static uint4 toArgs( bool value );
    static bool  isSelected( GPUMessageContext context );
    static bool  takeLogBudget( uint messageID );
    static void  write( GPUMessageContext context, uint messageID, uint4 argumentBits );
    static void  noteCheck( inout GPUMessageChecks checks, uint conditionID, uint value );
    static void  flushChecks( GPUMessageChecks checks );
    static bool  isFinite( float value );
    static bool  isFinite( float3 value );
    static bool  isFinite( float4 value );
};

static uint GPUMessage::toBits( uint value )
{
    return value;
}
static uint GPUMessage::toBits( int value )
{
    return asuint( value );
}
static uint GPUMessage::toBits( float value )
{
    return asuint( value );
}
static uint GPUMessage::toBits( bool value )
{
    return value ? 1u : 0u;
}

/** @brief 값 하나를 인자 칸 넷에 앞에서부터 싣습니다. 남는 칸은 0 이다. */
static uint4 GPUMessage::toArgs( uint value )
{
    return uint4( value, 0u, 0u, 0u );
}
static uint4 GPUMessage::toArgs( uint2 value )
{
    return uint4( value, 0u, 0u );
}
static uint4 GPUMessage::toArgs( uint3 value )
{
    return uint4( value, 0u );
}
static uint4 GPUMessage::toArgs( uint4 value )
{
    return value;
}
static uint4 GPUMessage::toArgs( int value )
{
    return uint4( asuint( value ), 0u, 0u, 0u );
}
static uint4 GPUMessage::toArgs( int2 value )
{
    return uint4( asuint( value ), 0u, 0u );
}
static uint4 GPUMessage::toArgs( int3 value )
{
    return uint4( asuint( value ), 0u );
}
static uint4 GPUMessage::toArgs( int4 value )
{
    return asuint( value );
}
static uint4 GPUMessage::toArgs( float value )
{
    return uint4( asuint( value ), 0u, 0u, 0u );
}
static uint4 GPUMessage::toArgs( float2 value )
{
    return uint4( asuint( value ), 0u, 0u );
}
static uint4 GPUMessage::toArgs( float3 value )
{
    return uint4( asuint( value ), 0u );
}
static uint4 GPUMessage::toArgs( float4 value )
{
    return asuint( value );
}
static uint4 GPUMessage::toArgs( bool value )
{
    return uint4( GPUMessage::toBits( value ), 0u, 0u, 0u );
}

/** @brief 이 호출이 CPU 가 고른 픽셀(`gpu.inspect x y`) · 스레드 · 정점 · 프리미티브인지입니다. 고른 것이 없으면(NO_COORD) 늘 거짓이다. */
static bool GPUMessage::isSelected( GPUMessageContext context )
{
    if ( context._x == SW_GPU_MESSAGE_NO_COORD )
        return false;
    if ( context._y == SW_GPU_MESSAGE_NO_COORD )
        return context._x == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_THREAD];
    if ( context._y == SW_GPU_MESSAGE_Y_VERTEX )
        return context._x == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_VERTEX];
    if ( context._y == SW_GPU_MESSAGE_Y_PRIMITIVE )
        return context._x == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_PRIMITIVE];
    return context._x == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_X] && context._y == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_Y];
}

/** @brief id 의 이번 프레임 예산이 남았으면 한 칸 쓰고 참입니다. 예산 칸은 id % 칸 수라 다른 id 와 칸을 나눌 수 있다 — 나누면 둘이 예산을 함께 쓴다. */
static bool GPUMessage::takeLogBudget( uint messageID )
{
    uint previous = 0u;
    InterlockedAdd( g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_UINTS + ( messageID % SW_GPU_MESSAGE_BUDGET_SLOTS )], 1u, previous );
    return previous < g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_LOG_BUDGET];
}

/**
 * @brief 기록 하나를 링에 적습니다. 순번은 누적 카운터의 원자 증가가 정한다 — 순번의 칸이 이미 쓰였으면 덮는다(한 바퀴 넘은 만큼은 CPU 가 버려진 수로 센다).
 * @details 순번 + 1 을 **맨 나중에** 쓴다. CPU 는 순번이 맞는 칸만 믿는다(쓰다 만 칸 · 덮인 칸을 거른다).
 */
static void GPUMessage::write( GPUMessageContext context, uint messageID, uint4 argumentBits )
{
    uint sequence = 0u;
    InterlockedAdd( g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_COUNTER], 1u, sequence );
    const uint base                                             = SW_GPU_MESSAGE_HEADER_UINTS + SW_GPU_MESSAGE_BUDGET_SLOTS + ( sequence % SW_GPU_MESSAGE_RING_CAPACITY ) * SW_GPU_MESSAGE_RECORD_UINTS;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ID]             = messageID;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_X]              = context._x;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_Y]              = context._y;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARGUMENT0]      = argumentBits.x;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARGUMENT0 + 1u] = argumentBits.y;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARGUMENT0 + 2u] = argumentBits.z;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARGUMENT0 + 3u] = argumentBits.w;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_SEQUENCE]       = sequence + 1u;
}

/** @brief 틀린 검사를 기억합니다. 이미 기억한 것이 있으면 그대로 둔다. 첫 실패가 원인이고 뒤 실패는 대개 그 결과다. */
static void GPUMessage::noteCheck( inout GPUMessageChecks checks, uint conditionID, uint value )
{
    if ( checks._id == 0u )
    {
        checks._id    = conditionID;
        checks._value = value;
    }
}

/** @brief 기억한 첫 실패를 기록 하나로 적습니다. 없으면 아무것도 하지 않는다. */
static void GPUMessage::flushChecks( GPUMessageChecks checks )
{
    if ( checks._id != 0u )
        GPUMessage::write( checks._context, checks._id, uint4( checks._value, 0u, 0u, 0u ) );
}

// 지수가 모두 1 이면 NaN · Inf 다. 비트로 가른다 — FXC 는 /Gis 없이 isnan 을 지우고(X3577), Tint 는 IsNan 을 받지 않는다.
static bool GPUMessage::isFinite( float value )
{
    return ( asuint( value ) & 0x7FFFFFFFu ) < 0x7F800000u;
}
static bool GPUMessage::isFinite( float3 value )
{
    return GPUMessage::isFinite( value.x ) && GPUMessage::isFinite( value.y ) && GPUMessage::isFinite( value.z );
}
static bool GPUMessage::isFinite( float4 value )
{
    return GPUMessage::isFinite( value.xyz ) && GPUMessage::isFinite( value.w );
}

    #define SW_GPU_MESSAGE_ARGS( a0, a1, a2, a3 ) uint4( GPUMessage::toBits( a0 ), GPUMessage::toBits( a1 ), GPUMessage::toBits( a2 ), GPUMessage::toBits( a3 ) )
    #define SW_GPU_PRINT_TEXT( message, text, value )                                                                        \
        if ( GPUMessage::isSelected( message ) )                                                                             \
        {                                                                                                                    \
            GPUMessage::write( message, SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_INFO, text ), GPUMessage::toArgs( value ) ); \
        }
    #define SW_GPU_LOG( message, text, value )                                                                               \
        if ( GPUMessage::takeLogBudget( SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_INFO, text ) ) )                             \
        {                                                                                                                    \
            GPUMessage::write( message, SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_INFO, text ), GPUMessage::toArgs( value ) ); \
        }
    #define SW_GPU_ASSERT( message, condition, text, value )                                                                  \
        if ( ( condition ) == false )                                                                                         \
        {                                                                                                                     \
            GPUMessage::write( message, SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_ERROR, text ), GPUMessage::toArgs( value ) ); \
        }
    #define SW_GPU_WARN( message, condition, text, value )                                                                      \
        if ( ( condition ) == false )                                                                                           \
        {                                                                                                                       \
            GPUMessage::write( message, SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_WARNING, text ), GPUMessage::toArgs( value ) ); \
        }
    #define SW_GPU_CHECK( checks, condition, text, value )                                                 \
        if ( ( condition ) == false )                                                                      \
        {                                                                                                  \
            GPUMessage::noteCheck( checks, SW_GPU_TEXT_ID( SW_GPU_MESSAGE_SEVERITY_ERROR, text ), value ); \
        }
    #define SW_GPU_CHECKS_BEGIN( checks, message ) \
        {                                          \
            GPUMessageChecks checks = GPUMessageChecks::start( message );
    #define SW_GPU_CHECKS_END( checks )    \
        GPUMessage::flushChecks( checks ); \
        }

#else // !SW_GPU_MESSAGES_ENABLED

    #define SW_GPU_PRINT_TEXT( message, text, value )
    #define SW_GPU_LOG( message, text, value )
    #define SW_GPU_ASSERT( message, condition, text, value )
    #define SW_GPU_WARN( message, condition, text, value )
    #define SW_GPU_CHECK( checks, condition, text, value )
    #define SW_GPU_CHECKS_BEGIN( checks, message ) \
        {                                          \
            GPUMessageChecks checks = GPUMessageChecks::start( message );
    #define SW_GPU_CHECKS_END( checks ) }

#endif // SW_GPU_MESSAGES_ENABLED

#endif // SW_ENGINE_GPUMESSAGE_HLSLI
