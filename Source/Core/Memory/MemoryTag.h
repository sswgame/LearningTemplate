/**
 * @file MemoryTag.h
 * @brief 할당을 "무엇에 쓰는 메모리인가" 로 나누는 태그와, 태그를 거는 스코프입니다(UE LLM 의 태그와 같은 역할).
 * @details 태그는 스레드 로컬 값 하나입니다. `Memory::allocate` 가 그 값을 할당 헤더에 적고 `MemoryProfiler` 가 태그별로 셉니다.
 *          해제는 헤더에 적힌 태그로 빼므로 어느 스레드 · 어느 스코프에서 해제해도 같은 줄에서 빠집니다.
 *
 *          - 태그를 붙이는 곳은 하위 시스템의 진입점입니다(기동 단계 · 에셋 종류별 로드 · 씬 로드 · 렌더러 · 모듈 호출). 안쪽 함수마다 걸지 않습니다.
 *          - 태스크는 만든 쪽의 태그를 노드에 담아 실행하는 동안 그 태그를 씁니다(`TaskSubsystem`). 워커에서 하는 로드도 같은 줄에 잡힙니다.
 *          - 새 스레드는 만든 스레드의 태그에서 시작합니다(`sw::thread` 의 진입점이 겁니다). 전용 워커의 일(`DedicatedWorker`)과 멀티캐스트 구독도 넣은 쪽 · 구독한 쪽의 태그를
 *            나릅니다. 스레드 함수와 콜백이 태그를 인자로 받아 걸지 않습니다.
 *          - 스코프는 배포본(`SW_SHIPPING`)이 아닌 모든 구성에서 일합니다(TLS 값 하나를 쓰고 되돌린다). 배포본에는 할당 헤더도 프로파일러도 없어 비용이 0 입니다.
 *          - 태그를 붙이는 자리를 옮기면 예산의 태그 줄이 함께 움직인다 — `FrameProfileReport::kInstrumentationVersion` 을 올린다.
 *          - 명시 태그: 스코프 밖에서 용도가 정해진 버퍼는 `Memory::allocate( size, tag )` 로 그 자리에서 태그를 줍니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @brief 할당의 용도입니다. 모듈이 아니라 "무엇을 담는가" 로 나눕니다.
     * @details 줄은 `SW_MEMORY_TAG_LIST` 한 곳에만 더한다 — 열거형과 이름 표(`kArrMemoryTagName`, 보고 · 예산 파일의 키)가 같은 목록에서 나온다.
     */
    // clang-format off
#define SW_MEMORY_TAG_LIST( X )                                                                                                   \
    X( Unknown )    /* 태그를 걸지 않은 곳. 이 줄이 크면 진입점이 빠진 것이다 */                                                   \
    X( EngineMisc ) /* 엔진 서비스의 나머지(로거 · 명령줄 · 전역 변수 · 이벤트 · 설정 · 입력 · 현지화) */                           \
    X( Task )       /* 태스크 매니저 · 워커 큐 · 노드 풀 */                                                                         \
    X( Reflection ) /* 타입 레지스트리 · TypeInfo · 프로퍼티 표 */                                                                  \
    X( Asset )      /* 에셋 데이터베이스 · 팩 색인 · 스트리밍 큐(에셋 본문은 종류별 줄로 간다) */                                  \
    X( Scene )      /* 씬 · GameObject · 컴포넌트 저장소 · 트랜스폼 계층 · 프리팹 인스턴스 */                                       \
    X( Texture )    /* 텍스처 디코드 · 캐시 */                                                                                      \
    X( Mesh )       /* 메시 정점 · 인덱스 · 메시 생성 */                                                                            \
    X( Material )   /* 머티리얼 · 머티리얼 인스턴스 · 캐시 */                                                                       \
    X( Shader )     /* 셰이더 캐시 · 컴파일 결과 · 리플렉션 매니페스트 · 바인딩 레이아웃 */                                         \
    X( Animation )  /* 애니메이션 클립 · 스켈레톤 · 그래프 · 스프라이트 클립 */                                                     \
    X( Audio )      /* 오디오 시스템 · 사운드 데이터 */                                                                             \
    X( Physics )    /* 물리 월드 · 바디 · 충돌 구조 */                                                                              \
    X( Navigation ) /* 내비메시 타일 · 베이크 중간 결과 · 질의 노드 · 군중 */                                                       \
    X( RenderCPU )  /* 렌더러의 CPU 측(FrameRenderer · GPUScene · 렌더 그래프 · PSO 캐시 · RHI 디바이스 · 렌더 스레드) */            \
    X( UI )         /* 런타임 UI(HUD · 위젯 · 대사 상자) — 에디터 UI 는 Editor */                                                   \
    X( Script )     /* 데이터로 짠 실행 그래프(대사 그래프 · 시퀀스 · 이후의 스크립트 VM) */                                        \
    X( Editor )     /* 에디터 모듈 */                                                                                               \
    X( Game )       /* 게임 모듈 */
    // clang-format on

    enum class MemoryTag : uint8
    {
#define SW_MEMORY_TAG_ENUMERATOR( name ) name,
        SW_MEMORY_TAG_LIST( SW_MEMORY_TAG_ENUMERATOR )
#undef SW_MEMORY_TAG_ENUMERATOR
        MaxTags,
    };

    /** @brief 태그마다 이름입니다(열거자 이름 그대로 — 메모리 보고 · 예산 파일의 키). */
    inline constexpr const utf8* kArrMemoryTagName[] = {
#define SW_MEMORY_TAG_NAME( name ) #name,
        SW_MEMORY_TAG_LIST( SW_MEMORY_TAG_NAME )
#undef SW_MEMORY_TAG_NAME
    };

    /** @brief 태그 줄 수입니다(`MaxTags` 를 뺀 값의 개수). */
    inline constexpr uint32 kMemoryTagCount = static_cast<uint32>( MemoryTag::MaxTags );

    /** @brief 태그의 이름입니다. 범위 밖 값은 "Invalid" 입니다. 프로파일러 없이도 읽는다(외부 프로파일러 · 예산 표 · 패널). */
    [[nodiscard]] constexpr const utf8* getMemoryTagName( MemoryTag tag )
    {
        const uint32 tagIndex = static_cast<uint32>( tag );
        return tagIndex < kMemoryTagCount ? kArrMemoryTagName[tagIndex] : "Invalid";
    }

    /** @brief 이름(철자 그대로)으로 태그를 찾습니다. 데이터(예산 표)가 태그를 이름으로 적습니다. 모르는 이름이면 false 이고 @p outTag 는 그대로입니다. */
    [[nodiscard]] constexpr bool tryGetMemoryTagByName( string_view name, MemoryTag& outTag )
    {
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            if ( name == kArrMemoryTagName[tagIndex] )
            {
                outTag = static_cast<MemoryTag>( tagIndex );
                return true;
            }
        }
        return false;
    }

    /** @brief 태그 스코프가 일하는 구성인지입니다. 아니면 `ScopedMemoryTag` 는 아무 일도 하지 않습니다. */
    inline constexpr bool kMemoryTagScopesEnabled = build::kShipping == false;
} // namespace sw
