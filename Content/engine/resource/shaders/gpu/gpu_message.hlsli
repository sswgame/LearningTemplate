/**
 * gpu_message.hlsli — 셰이더 메시지 채널: 출력 · 로그 · assert (언리얼 ShaderPrint · ShaderDebug, 유니티 셰이더 printf 선과 같은 자리).
 *
 * 셰이더가 (메시지 id, 픽셀 · 스레드, 인자 넷)을 UAV 링에 원자적으로 적는다. CPU 가 몇 프레임 뒤 비동기 되읽기로 읽어 id 의 서식으로 풀어 로그로 낸다
 * (C++: Source/Engine/Rendering/Graphics/Debug/GPUMessageChannel.h `GPUMessageChannel`). GPU 에는 문자열이 없다 — 서식 · 심각도 · 인자 종류는 CPU 표(`SW_GPU_MESSAGE_FORMAT`)가 id 로 정한다.
 * 버퍼 배치와 id 는 gpu_message_ids.hlsli.
 *
 * 쓰는 법(컴퓨트 · 픽셀 셰이더, 슬롯 u4):
 *   #include "gpu/gpu_message.hlsli"                                   // common.hlsli(또는 binding.hlsli) 뒤
 *   SW_GPU_MESSAGE_THREAD( message, dispatchThreadID.x );         // 컴퓨트 진입점 처음: 문맥 변수 message 를 만든다(기록의 스레드, `gpu.thread` 선택과 비교하는 값)
 *   SW_GPU_MESSAGE_PIXEL( message, input._position );             // 픽셀 진입점 처음: SV_Position 의 정수 좌표(`gpu.inspect x y` 선택과 비교하는 값)
 *   SW_GPU_PRINT( message, SW_GPU_MESSAGE_ID_X, a, b, c, 0 );     // 고른 픽셀 · 스레드 하나만 적는다(인자 넷, 쓰지 않는 칸은 0)
 *   SW_GPU_LOG( message, SW_GPU_MESSAGE_ID_X, a, b, c, d );       // 누구든 적되 id 당 프레임 예산(`-gv_gpuMessageLogBudget`)까지만
 *   SW_GPU_ASSERT( message, level < levelCount, SW_GPU_ASSERT_ID_CULL_LOD_LEVEL, level );        // 틀리면 적는다(값 하나)
 *   SW_GPU_ASSERT_ARGS( message, i < count, SW_GPU_ASSERT_ID_X, i, count, base, 0 );             // 틀리면 문맥 인자 넷과 함께 적는다
 *   SW_GPU_CHECKS_BEGIN( checks, message )                        // 미뤄 적는 검사 묶음을 연다(블록 `{` 를 연다)
 *       helper( ..., checks );                                    // 도우미는 `inout GPUMessageChecks checks` 를 받는다
 *       SW_GPU_CHECK( checks, i < count, SW_GPU_ASSERT_ID_X, i ); // 틀리면 묶음에서 처음 틀린 것만 기억한다(읽기 도우미 · 루프 안처럼 펼쳐지는 자리)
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
 * **메시지 대상 패스에서만 쓴다.** 패스 표의 `kGPUMessageTarget` 패스는 늘 `SW_GPU_MESSAGE_TARGET` 을 받는다(`RenderPassKindInfo::selectShader`, 쿠커와 런타임이 같은 함수).
 * 그 define 이 없으면 문맥 형식(GPUMessageContext · GPUMessageChecks)을 선언하지 않고 매크로는 선언되지 않은 이름 `SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS` 로 펼친다.
 * 그래서 대상이 아닌 패스 셰이더가 메시지를 쓰면 쿡이 컴파일 오류로 멈춘다.
 * 대상이 아닌 패스는 메시지 변형으로 컴파일되는 일이 없어 매크로가 늘 비고, 그 검사는 조용히 사라진다. 같은 파일을 대상 밖에서도 쓰면(fullscreen_blit 의 빛 쿠키 아틀라스,
 * gpu_cull 의 간접 인자 커널) 그 자리만 `#if defined( SW_GPU_MESSAGE_TARGET )` 로 가둔다.
 *
 * **퍼뮤테이션이다.** 대상 패스 셰이더에 `SW_GPU_MESSAGES_ENABLED` 까지 정의될 때만 버퍼를 선언하고 기록을 낸다. 아니면 기록 매크로가 비어 코드도 바인딩(u4)도 없다. Shipping 은 그 define 을
 * 붙이지 않는다(`GPUMessageChannel::isRequested`). 조건 · 인자 식도 평가하지 않으므로 부작용 있는 식을 넣지 않는다. 문맥 값과 그 인자는 두 구성 모두 있지만
 * 메시지 변형이 아니면 읽는 곳이 없어 컴파일러가 지운다(셰이더 함수는 모두 인라인된다).
 */

#ifndef SW_ENGINE_GPUMESSAGE_HLSLI
#define SW_ENGINE_GPUMESSAGE_HLSLI

#include "shared/gpu/gpu_message_ids.hlsli"

#if defined( SW_GPU_MESSAGES_ENABLED ) && !defined( SW_GPU_MESSAGE_TARGET )
    #error "SW_GPU_MESSAGES_ENABLED without SW_GPU_MESSAGE_TARGET - only kGPUMessageTarget passes get the message variant (RenderPassKindInfo::selectShader)"
#endif

#if defined( SW_GPU_MESSAGE_TARGET )

/** @brief 기록을 내는 호출(픽셀 또는 컴퓨트 스레드)입니다. 진입점이 SW_GPU_MESSAGE_THREAD · SW_GPU_MESSAGE_PIXEL 로 만든다. */
struct GPUMessageContext
{
    uint _x; // 픽셀 x 또는 디스패치 스레드
    uint _y; // 픽셀 y, 스레드 기록이면 NO_COORD

    static GPUMessageContext forThread( uint thread );
    static GPUMessageContext forPixel( float4 svPosition );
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

/** @brief SW_GPU_CHECKS_BEGIN · END 묶음 안에서 처음 틀린 SW_GPU_CHECK 입니다. */
struct GPUMessageChecks
{
    GPUMessageContext _context;
    uint              _id;    // 처음 틀린 검사의 id(0 = 없음, assert id 는 1 부터다)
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

    #define SW_GPU_MESSAGE_THREAD( message, thread )    const GPUMessageContext message = GPUMessageContext::forThread( thread )
    #define SW_GPU_MESSAGE_PIXEL( message, svPosition ) const GPUMessageContext message = GPUMessageContext::forPixel( svPosition )

    #if defined( SW_GPU_MESSAGES_ENABLED )

SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_GPUMessageRW, SW_SLOT_GPU_MESSAGE_UAV );

struct GPUMessage
{
    static uint toBits( uint value );
    static uint toBits( int value );
    static uint toBits( float value );
    static uint toBits( bool value );
    static bool isSelected( GPUMessageContext context );
    static bool takeLogBudget( uint messageID );
    static void write( GPUMessageContext context, uint messageID, uint4 argBits );
    static void noteCheck( inout GPUMessageChecks checks, uint conditionID, uint value );
    static void flushChecks( GPUMessageChecks checks );
    static bool isFinite( float value );
    static bool isFinite( float3 value );
    static bool isFinite( float4 value );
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

/** @brief 이 호출이 CPU 가 고른 픽셀(`gpu.inspect x y`) 또는 스레드인지입니다. 고른 것이 없으면(NO_COORD) 늘 거짓이다. */
static bool GPUMessage::isSelected( GPUMessageContext context )
{
    if ( context._x == SW_GPU_MESSAGE_NO_COORD )
        return false;
    if ( context._y == SW_GPU_MESSAGE_NO_COORD )
        return context._x == g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_SELECT_THREAD];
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
static void GPUMessage::write( GPUMessageContext context, uint messageID, uint4 argBits )
{
    uint sequence = 0u;
    InterlockedAdd( g_GPUMessageRW[SW_GPU_MESSAGE_HEADER_COUNTER], 1u, sequence );
    const uint base                                        = SW_GPU_MESSAGE_HEADER_UINTS + SW_GPU_MESSAGE_BUDGET_SLOTS + ( sequence % SW_GPU_MESSAGE_RING_CAPACITY ) * SW_GPU_MESSAGE_RECORD_UINTS;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ID]        = messageID;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_X]         = context._x;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_Y]         = context._y;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARG0]      = argBits.x;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARG0 + 1u] = argBits.y;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARG0 + 2u] = argBits.z;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_ARG0 + 3u] = argBits.w;
    g_GPUMessageRW[base + SW_GPU_MESSAGE_RECORD_SEQUENCE]  = sequence + 1u;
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

static bool GPUMessage::isFinite( float value )
{
    return isnan( value ) == false && isinf( value ) == false;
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
        #define SW_GPU_PRINT( message, messageID, a0, a1, a2, a3 )                              \
            if ( GPUMessage::isSelected( message ) )                                            \
            {                                                                                   \
                GPUMessage::write( message, messageID, SW_GPU_MESSAGE_ARGS( a0, a1, a2, a3 ) ); \
            }
        #define SW_GPU_LOG( message, messageID, a0, a1, a2, a3 )                                \
            if ( GPUMessage::takeLogBudget( messageID ) )                                       \
            {                                                                                   \
                GPUMessage::write( message, messageID, SW_GPU_MESSAGE_ARGS( a0, a1, a2, a3 ) ); \
            }
        #define SW_GPU_ASSERT_ARGS( message, condition, conditionID, a0, a1, a2, a3 )             \
            if ( ( condition ) == false )                                                         \
            {                                                                                     \
                GPUMessage::write( message, conditionID, SW_GPU_MESSAGE_ARGS( a0, a1, a2, a3 ) ); \
            }
        #define SW_GPU_ASSERT( message, condition, conditionID, value ) SW_GPU_ASSERT_ARGS( message, condition, conditionID, value, 0u, 0u, 0u )
        #define SW_GPU_CHECK( checks, condition, conditionID, value ) \
            if ( ( condition ) == false )                             \
            {                                                         \
                GPUMessage::noteCheck( checks, conditionID, value );  \
            }
        #define SW_GPU_CHECKS_BEGIN( checks, message ) \
            {                                          \
                GPUMessageChecks checks = GPUMessageChecks::start( message );
        #define SW_GPU_CHECKS_END( checks )    \
            GPUMessage::flushChecks( checks ); \
            }

    #else // !SW_GPU_MESSAGES_ENABLED

        #define SW_GPU_PRINT( message, messageID, a0, a1, a2, a3 )
        #define SW_GPU_LOG( message, messageID, a0, a1, a2, a3 )
        #define SW_GPU_ASSERT_ARGS( message, condition, conditionID, a0, a1, a2, a3 )
        #define SW_GPU_ASSERT( message, condition, conditionID, value )
        #define SW_GPU_CHECK( checks, condition, conditionID, value )
        #define SW_GPU_CHECKS_BEGIN( checks, message ) \
            {                                          \
                GPUMessageChecks checks = GPUMessageChecks::start( message );
        #define SW_GPU_CHECKS_END( checks ) }

    #endif // SW_GPU_MESSAGES_ENABLED

#else // !SW_GPU_MESSAGE_TARGET

    // 대상이 아닌 패스에서 쓰면 오류 줄에 까닭이 보이도록 선언되지 않은 이름으로 펼친다.
    #define SW_GPU_MESSAGE_THREAD( message, thread )                              SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS
    #define SW_GPU_MESSAGE_PIXEL( message, svPosition )                           SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS
    #define SW_GPU_PRINT( message, messageID, a0, a1, a2, a3 )                    SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_LOG( message, messageID, a0, a1, a2, a3 )                      SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_ASSERT_ARGS( message, condition, conditionID, a0, a1, a2, a3 ) SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_ASSERT( message, condition, conditionID, value )               SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_CHECK( checks, condition, conditionID, value )                 SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_CHECKS_BEGIN( checks, message ) \
        {                                          \
            SW_GPU_MESSAGE_NEEDS_kGPUMessageTarget_PASS;
    #define SW_GPU_CHECKS_END( checks ) }

#endif // SW_GPU_MESSAGE_TARGET

#endif // SW_ENGINE_GPUMESSAGE_HLSLI
