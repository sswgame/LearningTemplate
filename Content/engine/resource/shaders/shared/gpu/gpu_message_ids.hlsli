/**
 * gpu_message_ids.hlsli — 셰이더 메시지 채널(SW_GPU_PRINT_TEXT · SW_GPU_LOG · SW_GPU_ASSERT)의 버퍼 배치와 번호 꼴의 **유일한 정본**(언리얼 ShaderPrint 의 버퍼 배치와 같은 자리).
 *
 * 이 파일은 순수 전처리기 정의만 담는다(#define 정수 + 주석). 그래서 HLSL 과 C++ 가 **같은 파일을 include** 한다 —
 * C++ 쪽은 링을 읽는 GPUMessageChannel.h 와 글을 번호로 바꾸는 ShaderMessageText.cpp 다.
 * 규칙은 binding_slots.hlsli 와 같다: #define 과 주석만, 값은 숫자 리터럴(정수 · `u` 접미)만.
 *
 * 버퍼 배치(uint 원소):
 *   머리 SW_GPU_MESSAGE_HEADER_UINTS 칸 — [0] 지금까지 적은 기록 수(누적 · GPU 만 쓴다 · 지우지 않는다) · [1] 고른 픽셀 x · [2] 고른 픽셀 y · [3] 고른 스레드 ·
 *     [4] SW_GPU_LOG 의 id 당 프레임 예산 · [5] 고른 정점 · [6] 고른 프리미티브 · [7] 예약. [1..6] 은 CPU 가 프레임마다 올린다(GPUMessageChannel::updateControl).
 *   예산 칸 SW_GPU_MESSAGE_BUDGET_SLOTS 칸 — SW_GPU_LOG 가 id % 칸 수 자리를 원자적으로 올려 예산을 넘으면 적지 않는다. CPU 가 프레임마다 0 으로 올린다.
 *   기록 SW_GPU_MESSAGE_RING_CAPACITY 칸(한 칸 SW_GPU_MESSAGE_RECORD_UINTS 개) — [0] 메시지 id · [1] 픽셀 x 또는 스레드 · 정점 · 프리미티브 번호 · [2] 픽셀 y 또는 번호의 종류(NO_COORD · Y_VERTEX · Y_PRIMITIVE) ·
 *     [3..6] 인자 넷(비트 — 종류는 글의 서식 `%f` · `%u` 가 정한다) · [7] 순번 + 1(0 = 빈 칸 — 마지막에 쓴다).
 *   순번 s 의 칸은 s % 용량 이다 — 링이 한 바퀴 돌면 오래된 기록이 덮이고, CPU 가 지난번 읽은 누적 수와의 차에서 덮인 수를 센다(버려진 수만 센다).
 */

#ifndef SW_ENGINE_GPUMESSAGEIDS_HLSLI
#define SW_ENGINE_GPUMESSAGEIDS_HLSLI

// 버퍼 배치
#define SW_GPU_MESSAGE_RING_CAPACITY  8192 // 약 256 KB. 어느 패스든 적을 수 있어 한 프레임의 기록이 많다(512 칸일 때는 화면의 한 줄도 담지 못했다)
#define SW_GPU_MESSAGE_HEADER_UINTS   8
#define SW_GPU_MESSAGE_BUDGET_SLOTS   64
#define SW_GPU_MESSAGE_RECORD_UINTS   8
#define SW_GPU_MESSAGE_ARGUMENT_COUNT 4
#define SW_GPU_MESSAGE_CONTROL_UINTS  71    // 머리 [1..7] 7 칸 + 예산 64 칸 — CPU 가 프레임마다 올리는 구간(머리 [0] 카운터는 건드리지 않는다)
#define SW_GPU_MESSAGE_BUFFER_UINTS   65608 // 머리 8 + 예산 64 + 8192 칸 x 8 — 위 값들의 식이다(산술식 금지라 값으로 적고 GPUMessageChannel.h 가 static_assert 로 확인한다)

// 머리 칸 번호
#define SW_GPU_MESSAGE_HEADER_COUNTER          0
#define SW_GPU_MESSAGE_HEADER_SELECT_X         1
#define SW_GPU_MESSAGE_HEADER_SELECT_Y         2
#define SW_GPU_MESSAGE_HEADER_SELECT_THREAD    3
#define SW_GPU_MESSAGE_HEADER_LOG_BUDGET       4
#define SW_GPU_MESSAGE_HEADER_SELECT_VERTEX    5
#define SW_GPU_MESSAGE_HEADER_SELECT_PRIMITIVE 6

// 기록 칸 번호
#define SW_GPU_MESSAGE_RECORD_ID        0
#define SW_GPU_MESSAGE_RECORD_X         1
#define SW_GPU_MESSAGE_RECORD_Y         2
#define SW_GPU_MESSAGE_RECORD_ARGUMENT0 3
#define SW_GPU_MESSAGE_RECORD_SEQUENCE  7

// 좌표가 없다는 값 — 스레드 기록의 y, 아무것도 고르지 않은 선택 칸.
#define SW_GPU_MESSAGE_NO_COORD 4294967295u
// 기록의 y 칸이 픽셀 y 대신 담는 종류 표지 — 그 기록의 x 가 정점 · 프리미티브 번호다(스레드 기록의 표지는 NO_COORD). 렌더 타깃 높이보다 훨씬 커 픽셀 y 와 겹치지 않는다.
#define SW_GPU_MESSAGE_Y_VERTEX    4294967294u
#define SW_GPU_MESSAGE_Y_PRIMITIVE 4294967293u

// 쓰기 슬롯 — SW_SLOT_GPU_MESSAGE_UAV(binding_slots.hlsli 3 절, u7). 컴퓨트 · 그래픽스 단계가 같은 번호를 쓰고 셰이더 소유 쓰기 버퍼 · RW 텍스처와 겹치지 않으므로 어느 셰이더든 메시지를 가질 수 있다.
// 그래픽스 단계는 DX11 에서 u 번호가 렌더 타깃 칸과 같은 자리라 렌더 타깃이 여덟 장인 패스에서만 걸지 못한다.
#include "shared/binding/binding_slots.hlsli"

// 메시지 번호 — 위 2 비트가 심각도, 아래 30 비트가 파일 이름과 글의 해시다. 번호는 셰이더 컴파일이 글에서 만든다(ShaderMessageText::resolveAll). 심각도가 1 부터라 번호 0 은 없다.
// 심각도는 한 자리 숫자로 적는다 — 전처리한 글의 `SW_GPU_TEXT_ID( 심각도, "글" )` 을 그 꼴로 읽는다.
#define SW_GPU_MESSAGE_SEVERITY_SHIFT   30
#define SW_GPU_MESSAGE_SEVERITY_INFO    1
#define SW_GPU_MESSAGE_SEVERITY_WARNING 2
#define SW_GPU_MESSAGE_SEVERITY_ERROR   3

// 구문 검사 도구(`shader-syntax-check`)는 전처리한 글을 거치지 않고 컴파일러를 바로 부르므로 여기서 글을 버린다. 엔진 · 쿠킹은 이 정의를 켜지 않는다.
#if defined( SW_SHADER_SYNTAX_CHECK )
    #define SW_GPU_TEXT_ID( severity, text ) ( uint( severity ) << SW_GPU_MESSAGE_SEVERITY_SHIFT )
#endif

#endif // SW_ENGINE_GPUMESSAGEIDS_HLSLI
