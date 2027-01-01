/**
 * @file RenderGraph.h
 * @brief 렌더 패스 사이의 데이터 의존성을 분석하고 DAG 기반으로 스케줄링하는 RenderGraph 를 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/IClock.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RenderGraphImportedResourceTable;
    class IRHICommandList;
    class IRHIDevice;
    class IRHIPassCommandList;
    class FrameGraphExecutor;
    class TaskSubsystem;

    /**
     * @enum RenderGraphResourceType
     * @brief 그래프가 아는 자원의 수명 종류입니다. 파이프라인 XML 의 `_listResource` 가 `_type` 로 적습니다(첨부는 늘 Transient).
     * @details 언리얼 RDG 의 트랜지언트 텍스처 · 외부 자원(`RegisterExternalTexture`) · 추출(`QueueTextureExtraction`)로 잇는 히스토리의 구분과 같다.
     *          Transient 만 그래프 안에서 쓰고 버리며 메모리를 나눌 후보다. 나머지 둘은 그래프보다 오래 살아 수명이 그래프 전체이고, "쓰지 않고 읽는다" 경고가 없다.
     */
    ENUM()
    enum class RenderGraphResourceType : uint8
    {
        Transient,  ///< 그래프 안에서 쓰고 버리는 첨부 · 버퍼(`RenderGraph::createBuffer`)입니다. 선언하지 않은 이름의 값입니다.
        Persistent, ///< 프레임을 넘어 내용이 이어지는 자원입니다(깊이 히스토리 · 가림 타일 · 입자 상태 · 프로브 기록). 이번 프레임에 쓰기 전에 읽으면 지난 프레임 값입니다.
        External,   ///< 그래프 밖 서브시스템이 갖고 프레임마다 채우는 자원입니다(인스턴스 버퍼 · 라이트 버퍼 · 컬링 결과). 그래프는 접근 순서만 정합니다.
    };

    /**
     * @enum RenderGraphAccess
     * @brief 패스가 자원을 쓰는 방식입니다 — 그래프가 이것에서 RHI 상태를 정한다(SRV → 셰이더 읽기, UAV → UAV, 간접 인자 → IndirectArgument …).
     * @details 언리얼 RDG 의 `ERHIAccess`(SRVCompute · UAVCompute · RTV · DSVRead · DSVWrite · IndirectArgs · CopySrc · CopyDestination), Adria `RGResourceAccess` 자리다.
     *          쓰기 접근(`RenderGraphResourceAccess::isRenderGraphWriteAccess`)은 컴파일의 출력이고 나머지는 입력이다.
     */
    ENUM( Data = "RenderGraphAccessState" )
    enum class RenderGraphAccess : uint8
    {
        ShaderRead          ENUMERATOR( Data = { RHIBufferState::ShaderResource, RHITextureState::ShaderResource, 1, 1 } ),   ///< 셰이더 읽기(SRV)
        UnorderedAccess     ENUMERATOR( Data = { RHIBufferState::UnorderedAccess, RHITextureState::UnorderedAccess, 1, 1 } ), ///< 셰이더 읽고 쓰기(UAV) — 같은 상태가 이어져도 레벨 사이에는 UAV 배리어가 든다
        UnorderedAccessRead ENUMERATOR( Data = { RHIBufferState::UnorderedAccess, RHITextureState::UnorderedAccess, 1, 1 } ), ///< RW 텍스처 · 버퍼로 읽기만 한다(상태는 UAV, 쓰기가 아니다 — WebGPU read-only storage 자리). 에뮬 백엔드의 컴퓨트는 샘플 텍스처를 읽지 못해 이렇게 읽는다
        RenderTarget        ENUMERATOR( Data = { RHIBufferState::Common, RHITextureState::RenderTarget, 0, 1 } ),             ///< 색 첨부 쓰기
        DepthRead           ENUMERATOR( Data = { RHIBufferState::Common, RHITextureState::ShaderResource, 0, 1 } ),           ///< 깊이 첨부 읽기 전용(깊이 판정만)
        DepthWrite          ENUMERATOR( Data = { RHIBufferState::Common, RHITextureState::RenderTarget, 0, 1 } ),             ///< 깊이 첨부 쓰기
        IndirectArgs        ENUMERATOR( Data = { RHIBufferState::IndirectArgument, RHITextureState::ShaderResource, 1, 0 } ), ///< 간접 그리기 · 디스패치 인자
        CopySource          ENUMERATOR( Data = { RHIBufferState::CopySource, RHITextureState::ShaderResource, 1, 0 } ),       ///< 복사 원본
        CopyDestination     ENUMERATOR( Data = { RHIBufferState::CopyDestination, RHITextureState::ShaderResource, 1, 0 } ),  ///< 복사 대상
        Count,                                                                                                                ///< 접근 수
    };

    /** @brief 접근 하나가 버퍼 · 텍스처를 옮길 상태입니다. 그 자원 종류에 뜻이 없는 접근은 깃발이 꺼져 있다(렌더 타깃은 버퍼에 없고 복사 · 간접 인자는 텍스처에 없다). optional 은 constexpr 값에 못 담는다. */
    struct RenderGraphAccessState
    {
        RHIBufferState  _bufferState;
        RHITextureState _textureState;
        uint8           _bBuffer  : 1; ///< 버퍼에 뜻이 있는 접근이다
        uint8           _bTexture : 1; ///< 텍스처에 뜻이 있는 접근이다
    };

    /** @struct RenderGraphResourceAccess @brief 패스 하나가 자원 하나를 쓰는 방식입니다(이름 · 접근 · 종류). 접근 핸들(`RenderGraphHandle`)이 이것으로 바뀐다. */
    struct RenderGraphResourceAccess
    {
        hashed_string     _resource;
        RenderGraphAccess _access{ RenderGraphAccess::ShaderRead };
        RHIViewableType   _viewable{ RHIViewableType::Texture };
        uint8             _bFirstWrite{ 0 }; ///< 이 실행 계획에서 그 자원을 처음 쓰는 접근이다 — 선언이 아니라 계획이 정한다(`RenderGraph::markFirstWrites`)

        /** @brief @p access 가 내용을 바꾸면 true 입니다(UAV · 렌더 타깃 · 깊이 쓰기 · 복사 대상). */
        static constexpr bool isRenderGraphWriteAccess( RenderGraphAccess access )
        {
            return access == RenderGraphAccess::UnorderedAccess || access == RenderGraphAccess::RenderTarget || access == RenderGraphAccess::DepthWrite ||
                   access == RenderGraphAccess::CopyDestination;
        }

        /** @brief @p access 를 그래픽스 큐만 받으면 true 입니다(첨부) — 비동기 컴퓨트 패스는 선언할 수 없다. */
        static constexpr bool isRenderGraphGraphicsOnlyAccess( RenderGraphAccess access )
        {
            return access == RenderGraphAccess::RenderTarget || access == RenderGraphAccess::DepthRead || access == RenderGraphAccess::DepthWrite;
        }

        // 그래프 접근 → RHI 상태입니다(`RenderGraphAccessState`). 레벨 배리어 · 패스 안 전이 · 버퍼 보기의 되돌릴 상태가 이 값 하나를 본다.
        /** @brief 버퍼 RHI 상태입니다. 첨부 접근(렌더 타깃 · 깊이)은 버퍼에 없다 — 없음입니다. */
        SW_API static optional<RHIBufferState> findRenderGraphBufferState( RenderGraphAccess access );
        /** @brief 텍스처 RHI 상태입니다(깊이는 형식이 DSV · 깊이 읽기 전용을 고른다). 복사 · 간접 인자는 없음 — 복사는 `blitTexture` 가 스스로 옮긴다. */
        SW_API static optional<RHITextureState> findRenderGraphTextureState( RenderGraphAccess access );
    };

    /**
     * @struct RenderGraphHandle
     * @brief 접근 종류가 형식인 자원 핸들입니다 — 패스 선언(`RenderGraph::addPass`)이 받는다.
     * @details 언리얼 RDG `FRDGTextureSRVRef` · `FRDGBufferUAVRef`, Adria `RGTextureReadOnlyId` · `RGBufferReadWriteId` 자리다. 접근이 형식이라
     *          SRV 로 받은 자원을 UAV 로 쓰는 코드는 형식이 맞지 않는다. 패스 몸통은 같은 핸들로 RHI 핸들을 받는다(`RenderGraphPassContext::getBuffer`).
     */
    template <RHIViewableType kViewable, RenderGraphAccess kAccess>
    struct RenderGraphHandle
    {
        hashed_string _name;

        /** @brief 패스 선언의 접근 한 줄입니다. */
        operator RenderGraphResourceAccess() const { return RenderGraphResourceAccess{ _name, kAccess, kViewable }; } // NOLINT(misc-explicit-constructor): 선언 목록 `{ srv, uav }` 가 핸들을 그대로 받는다
    };

    using RenderGraphTextureSRV             = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::ShaderRead>;
    using RenderGraphTextureUAV             = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::UnorderedAccess>;
    using RenderGraphTextureUAVRead         = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::UnorderedAccessRead>;
    using RenderGraphRenderTarget           = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::RenderTarget>;
    using RenderGraphDepthRead              = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::DepthRead>;
    using RenderGraphDepthWrite             = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::DepthWrite>;
    using RenderGraphTextureCopySource      = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::CopySource>;
    using RenderGraphTextureCopyDestination = RenderGraphHandle<RHIViewableType::Texture, RenderGraphAccess::CopyDestination>;
    using RenderGraphBufferSRV              = RenderGraphHandle<RHIViewableType::Buffer, RenderGraphAccess::ShaderRead>;
    using RenderGraphBufferUAV              = RenderGraphHandle<RHIViewableType::Buffer, RenderGraphAccess::UnorderedAccess>;
    using RenderGraphIndirectArgs           = RenderGraphHandle<RHIViewableType::Buffer, RenderGraphAccess::IndirectArgs>;
    using RenderGraphBufferCopySource       = RenderGraphHandle<RHIViewableType::Buffer, RenderGraphAccess::CopySource>;
    using RenderGraphBufferCopyDestination  = RenderGraphHandle<RHIViewableType::Buffer, RenderGraphAccess::CopyDestination>;

    /**
     * @struct RenderGraphBarrier
     * @brief 그래프가 추론한 상태 전이 하나입니다. "이 자원을 이 상태로 바꿔야 한다" 는 뜻입니다.
     * @details 그래프는 자기가 가진 상태와 비교해서 실제로 바뀌는 것만 낸다. 같은 자원을 여러 패스가 읽어도,
     *          이미 그 상태여도 다시 내지 않는다.
     *
     *          읽기 · 쓰기 구분은 접근에서 나온다(`RenderGraphResourceAccess::isRenderGraphWriteAccess`).
     */
    struct RenderGraphBarrier
    {
        hashed_string               _resource;
        optional<RenderGraphAccess> _before;                                  ///< 바뀌기 전 접근 — 없으면 이 기록에서 처음 보는 자원이다
        RenderGraphAccess           _access{ RenderGraphAccess::ShaderRead }; ///< 바뀐 뒤의 접근 — 받는 쪽이 RHI 상태로 옮긴다
        RHIViewableType             _viewable{ RHIViewableType::Texture };
        uint8                       _bUAVBarrier{ 0 }; ///< 상태는 그대로 UAV 이고 앞 레벨의 UAV 쓰기를 기다린다(UAV → UAV)
        uint8                       _bFirstWrite{ 0 }; ///< 이 실행 계획의 첫 쓰기 앞이다 — 받는 쪽이 겹쳐 놓은 메모리를 넘겨받는다(`RenderGraphResourceAccess::_bFirstWrite`)
    };

    /**
     * @struct RenderGraphPassContext
     * @brief execute() 중에 패스 콜백에 넘기는 컨텍스트입니다.
     * @details 패스 몸통은 그래프 밖 자원을 선언한 접근 핸들로만 받는다(`getBuffer` · `getTexture` · `uavBarrier`) — 언리얼 RDG 패스 파라미터의 `FRDGBufferUAVRef`,
     *          Adria `RGPassContext::GetReadWriteBuffer` 자리다. 선언하지 않은 이름 · 접근은 오류를 남기고 무효 핸들(0)이라 손으로 묶을 길이 없다. 전이는 레벨 콜백이 냈다.
     *          패스 안 왕복(UAV ↔ 셰이더 읽기 — 그림자 캐시 층 · 자동 노출 · 가림 컬링 인자)은 쓰기로 선언한 자원만 `transition` 으로 한다. 쓰기 선언은 그래프가
     *          레벨 안 독점으로 가르므로(간선) 같은 레벨의 다른 패스가 그 자원을 만지지 않는다. 옮긴 접근은 노드에 적혀 그래프의 추적 상태가 된다 — 다음 소비자가 선언
     *          접근이 아니라 실제 끝 접근에서 이어진다.
     */
    struct SW_API RenderGraphPassContext
    {
        hashed_string                            _passName;                  ///< 실행 중인 패스 이름
        uint32                                   _payload{ 0 };              ///< `RenderGraph::addPass` 가 받은 패스 번호 — 받는 쪽이 이름 해시로 다시 찾지 않는다(파이프라인 패스 순번 등)
        const vector<RenderGraphResourceAccess>* _pListAccess{ nullptr };    ///< 이 패스가 선언한 접근 전부(이름으로 선언한 패스는 입력 = 셰이더 읽기, 출력 = 렌더 타깃)
        const RenderGraphImportedResourceTable*  _pResourceTable{ nullptr }; ///< 그래프 밖 자원의 RHI 핸들 표(프레임 그래프는 프레임 자원 표, 뷰 그래프는 지금 뷰의 엔진 자원 표 — 실행기가 싣는다). 없으면 핸들 요청은 모두 무효다
        void*                                    _pUserData{ nullptr };      ///< 이 실행을 부른 쪽의 상태(`RenderGraphExecutionContext::_pUserData`)

        /** @brief 이 패스가 선언한 버퍼 접근 @p handle 의 뷰 칸 @p slot 버퍼입니다. 선언하지 않은 접근 · 등록하지 않은 칸은 오류를 남기고 0 입니다. */
        template <RenderGraphAccess kAccess>
        RHIBufferHandle getBuffer( RenderGraphHandle<RHIViewableType::Buffer, kAccess> handle, uint32 slot = 0 ) const
        {
            return RHIBufferHandle{ findDeclaredHandle( handle, slot ) };
        }
        /** @brief 이 패스가 선언한 버퍼 접근 @p handle 의 뷰 칸 @p slot 을 읽는 SRV 번호입니다(패스 안에서 쓰고 나서 읽는 UAV 선언도 받는다). 규칙은 `getBuffer` 와 같고 SRV 없는 버퍼는 무효 번호입니다. */
        template <RenderGraphAccess kAccess>
        RHIBufferSRVIndex getBufferSRV( RenderGraphHandle<RHIViewableType::Buffer, kAccess> handle, uint32 slot = 0 ) const
        {
            return findDeclaredSRV( handle, slot );
        }
        /** @brief 이 패스가 쓰기로 선언한 버퍼 @p handle 의 뷰 칸 @p slot 의 UAV 번호입니다. 규칙은 `getBuffer` 와 같다. */
        RHIUnorderedAccessIndex getBufferUAV( RenderGraphBufferUAV handle, uint32 slot = 0 ) const;
        /**
         * @brief 한 패스 안의 연속 디스패치(HZB 밉 사슬 · 컬링 → 정렬)가 앞 디스패치의 UAV 쓰기를 기다리게 합니다(뷰 칸 @p slot).
         * @details UAV 핸들만 받는다 — SRV 로 선언한 버퍼로는 부를 수 없다(형식). 같은 상태의 연속이라 전이로는 알 수 없는 의존이다.
         */
        void uavBarrier( RenderGraphBufferUAV handle, uint32 slot = 0 ) const;
        /**
         * @brief 한 패스 안의 연속 디스패치가 앞 디스패치의 텍스처 UAV 쓰기를 기다리게 합니다(뷰 칸 @p slot) — 버퍼 판과 같은 모양이다. 텍스처 UAV 핸들만 받는다(형식).
         * @details 레벨 사이의 텍스처 UAV → UAV 는 레벨 콜백이 같은 배리어를 낸다(`RenderGraphBarrier::_bUAVBarrier`).
         */
        void uavBarrier( RenderGraphTextureUAV handle, uint32 slot = 0 ) const;
        /**
         * @brief 이 패스의 기록 면입니다 — 텍스처 상태 전이 · 기록 범위가 없는 형식이다(`IRHIPassCommandList`). 리스트가 없으면(GPU 없는 테스트) nullptr 입니다.
         * @details 전이는 그래프가 선언에서 내고, 패스 안 왕복은 `transition` 하나다. 패스 몸통에서 보이는 형식에 전체 리스트를 두지 않는다 — 선언하지 않은 자원을 병렬 기록에서
         *          옮기던 모양을 쓸 수 없게 한다.
         */
        IRHIPassCommandList* getCommandList() const;
        /** @brief 이 패스를 기록할 리스트를 싣습니다 — 그래프 실행(`recordPassBody`) · 실행기 · 테스트가 부른다. 다시 꺼내는 길은 패스 기록 면(`getCommandList`)뿐이다. */
        void setCommandList( IRHICommandList* pCmdList ) { _pCommandList = pCmdList; }
        /** @brief 패스 안 전이가 옮긴 접근을 적을 목록(`RenderGraph::BarrierBatch::_listExitAccess`)을 싣습니다 — 그래프 실행(`recordPassBody`)이 부른다. */
        void setExitAccesses( vector<RenderGraphResourceAccess>* pListExitAccess ) { _pListExitAccess = pListExitAccess; }
        /**
         * @brief 이 패스가 쓰기로 선언한 자원 @p handle(뷰 칸 @p slot)을 패스 안에서 접근 @p access 로 옮깁니다 — 패스 안 왕복(UAV 로 쓰고 같은 패스가 셰이더 읽기로 읽는다).
         * @details 읽기 접근 핸들로는 부를 수 없다(형식 — 읽기 선언은 그래프가 레벨 앞에서 옮긴다). 선언하지 않은 이름은 `getTexture` 와 같은 오류를 남기고 아무것도 내지 않는다.
         *          전이는 이 패스의 리스트(`_pCommandList`)에 들어가고, 그래프는 이 접근을 자원의 끝 접근으로 이어 받는다(이름마다 하나 — 칸이 여럿이면 모든 칸을 같은 접근으로 남긴다).
         *          패스 기록 면(`IRHIPassCommandList`)에는 전이가 없어 이 길 하나다.
         */
        template <RHIViewableType kViewable, RenderGraphAccess kAccess>
        void transition( RenderGraphHandle<kViewable, kAccess> handle, RenderGraphAccess access, uint32 slot = 0 ) const
        {
            static_assert( RenderGraphResourceAccess::isRenderGraphWriteAccess( kAccess ), "a pass transitions only resources it declared as written - the graph transitions read declarations" );
            transitionDeclared( handle, access, slot );
        }
        /**
         * @brief 이 패스가 선언한 @p handle 의 뷰 칸 @p slot 이 이번 프레임 표에 등록됐으면 true 입니다 — 오류를 남기지 않고 묻는다.
         * @details 등록 조건이 곧 실행 조건이다: 주인이 프레임 시작에 "이번 프레임에 도는가" 를 판정해 등록하고, 패스 몸통은 그 판정을 다시 하지 않고 이것만 본다.
         */
        template <RHIViewableType kViewable, RenderGraphAccess kAccess>
        [[nodiscard]] bool isRegistered( RenderGraphHandle<kViewable, kAccess> handle, uint32 slot = 0 ) const
        {
            return isDeclared( handle ) && findRegisteredHandle( handle, slot ) != 0;
        }
        /** @brief 이 패스가 실행 계획에서 자원 @p name 을 처음 쓰면 true 입니다(첨부의 첫 로드 동작이 이것을 따른다). 계획이 정한 값이라 패스를 기록하는 차례와 무관하다. */
        [[nodiscard]] bool isFirstWriter( const hashed_string& name ) const;

    private:
        /** @brief 이 패스가 @p access(이름 · 접근 · 종류)를 선언했으면 true 입니다. */
        bool isDeclared( const RenderGraphResourceAccess& access ) const;
        /** @brief 표에서 핸들을 찾습니다(선언 검사 · 오류 없음). 없으면 0 입니다. */
        uint64 findRegisteredHandle( const RenderGraphResourceAccess& access, uint32 slot ) const;
        /** @brief 선언한 접근이면 표에서 핸들을 찾습니다. 선언하지 않았거나 표에 없으면 오류를 남기고 0 입니다. */
        uint64            findDeclaredHandle( const RenderGraphResourceAccess& access, uint32 slot ) const;
        RHIBufferSRVIndex findDeclaredSRV( const RenderGraphResourceAccess& access, uint32 slot ) const;
        void              transitionDeclared( const RenderGraphResourceAccess& declared, RenderGraphAccess target, uint32 slot ) const;

    private:
        /// @brief 실행기의 개발 보기(`FrameGraphExecutor::prepareVisualizedAttachment` — `gpu.show` 가 선언 밖 첨부를 읽는 유일한 길)만 전체 리스트에 닿는다. 패스 몸통은 닿지 않는다.
        friend class FrameGraphExecutor;
        IRHICommandList*                   _pCommandList{ nullptr };    ///< 이 패스의 리스트(전체) — 전이 · UAV 배리어가 쓴다. 밖에는 패스 기록 면으로만 내준다
        vector<RenderGraphResourceAccess>* _pListExitAccess{ nullptr }; ///< 이 패스가 옮긴 접근. 이 패스를 기록하는 스레드만 쓴다
    };

    using RenderGraphPassExecuteFunction = Delegate<void( const RenderGraphPassContext& )>;

    /**
     * @struct RenderGraphLevelContext
     * @brief 한 레벨을 기록하기 직전에(직렬 경로에서는 패스마다) 그 레벨을 기록하는 스레드에서 넘기는 컨텍스트입니다.
     * @details 이 레벨을 위해 실제로 필요한 전이만 들어 있다. 받는 쪽은 이름으로 텍스처를 찾아
     *          `transitionTextureToShaderRead` 와 `transitionTextureToRenderTarget` 을 미리 부른다.
     *          그러면 패스 콜백이 이미 맞는 상태를 보므로 기록 중에 리소스 상태를 바꾸지 않는다.
     *          병렬 기록(`RenderGraph::executeParallel`)은 워커 여럿이 서로 다른 레벨을 동시에 부른다 — 받는 쪽은 공유 상태를 원자로만 바꾼다.
     */
    struct RenderGraphLevelContext
    {
        /// @brief 이 레벨 전에 발행해야 할 전이입니다. 중복도, 이미 맞는 상태도 없습니다(그래프가 걸러 냅니다).
        const vector<RenderGraphBarrier>* _pListBarrier{ nullptr };
        /// @brief 배리어를 기록할 커맨드 리스트입니다. 이 레벨(직렬 경로에서는 패스)을 이어 기록할 리스트입니다.
        IRHICommandList* _pCommandList{ nullptr };
        void*            _pUserData{ nullptr }; ///< 이 실행을 부른 쪽의 상태(`RenderGraphExecutionContext::_pUserData`)
    };

    using RenderGraphLevelPrologueFunction = Delegate<void( const RenderGraphLevelContext& )>;

    /** @brief `executeOnQueues` 가 큐 사이의 경계를 지나는 자리입니다(`RenderGraph::setQueueBoundary`). */
    ENUM()
    enum class RenderGraphQueueBoundary : uint8
    {
        GraphicsStop,   ///< 그래픽스 리스트를 잘라 내기 직전 — 지금 제출되는 조각의 끝이다
        GraphicsResume, ///< 다음 그래픽스 조각의 처음 — 앞 조각과의 사이에 GPU 가 쉴 수 있다(제출이 늦거나 컴퓨트를 기다린다)
        ComputeBegin,   ///< 비동기 컴퓨트 리스트의 처음
        ComputeEnd,     ///< 비동기 컴퓨트 리스트의 끝
    };
    using RenderGraphQueueBoundaryFunction = Delegate<void( IRHICommandList&, RenderGraphQueueBoundary )>;

    /** @brief `executeOnQueues` 가 그래프 끝에서 포크한 비동기 묶음을 조인하는 자리입니다. */
    ENUM()
    enum class RenderGraphFinalJoin : uint8
    {
        AtEnd,    ///< 그래프의 마지막 패스 뒤
        Deferred, ///< 남겨 둔다 — 결과를 처음 읽는 쪽이 `joinPendingAsync` 로 조인한다(언리얼 RDG 의 조인 위치). 같은 프레임 안에 반드시 조인한다
    };

    /**
     * @struct RenderGraphExecutionContext
     * @brief execute() 를 부를 때 쓰는 임시 상태와 메모리를 관리하는 컨텍스트입니다.
     */
    struct RenderGraphExecutionContext
    {
        vector<pair<hashed_string, RenderGraphAccess>> _listResourceState; ///< 이번 프레임에 본 자원과 그 마지막 접근(보지 않은 자원은 없다)
        unordered_map<hashed_string, size_t>           _mapResourceToIndex;
        uint32                                         _lastTransitionCount{ 0 };
        /// @brief 실행을 부른 쪽의 상태입니다. 그래프는 보지 않고 패스 · 레벨 콜백의 문맥에 그대로 싣는다 — 콜백은 노드에 하나라, 같은 그래프를 뷰마다 동시에 기록하면
        ///        어느 뷰의 것인지 이 값으로 가른다. `reset` 이 지우지 않는다.
        void* _pUserData{ nullptr };

        /**
         * @brief 다음 execute() 호출 전에 상태를 초기화합니다(capacity 를 다시 써서 할당을 만들지 않습니다).
         * @details 프레임마다 잊는 것은 의도한 동작이다. 전이는 그래프 밖에서도 일어난다. 패스가 선언하지
         *          않은 텍스처를 registerPassTexture 로 바인딩하거나, 리드백과 에디터 블릿이 상태를 바꾼다.
         *          지난 프레임의 상태를 이어 가면 그런 경우에 필요한 배리어를 건너뛴다. 그래서
         *          프레임 시작에는 아무것도 모르는 것으로 보고, 첫 사용마다 전이를 낸다. 진짜 상태를 아는
         *          것은 백엔드이고(DX12 는 상태가 같으면 배리어를 쏘지 않는다) 여기서 줄이는 것은 **한 프레임
         *          안의 중복**이다. 같은 자원을 세 패스가 읽어도 전이는 한 번이다.
         */
        void reset()
        {
            _listResourceState.clear();
            _mapResourceToIndex.clear();
            _lastTransitionCount = 0;
        }

        /**
         * @brief 자원을 접근 @p desired 로 옮기고 이전 접근을 반환합니다(O(1) 해시 맵).
         * @details 반환값이 desired 와 같으면 이미 그 상태라 전이가 필요 없다(UAV → UAV 는 부르는 쪽이 UAV 배리어로 본다). 처음 보는 자원은
         *          없음을 돌려준다 — 그 첫 전이는 실제로 필요하다.
         */
        optional<RenderGraphAccess> transitionTo( const hashed_string& resource, RenderGraphAccess desired )
        {
            const auto [it, bNewResource] = _mapResourceToIndex.try_emplace( resource, _listResourceState.size() );
            if ( bNewResource )
            {
                _listResourceState.push_back( { resource, desired } );
                ++_lastTransitionCount;
                return nullopt;
            }
            RenderGraphAccess&      entry  = _listResourceState[it->second].second;
            const RenderGraphAccess before = entry;
            if ( before != desired )
            {
                entry = desired;
                ++_lastTransitionCount;
            }
            return before;
        }

        /** @brief 그래프가 내지 않은 접근을 적습니다 — 들인 버퍼의 처음 접근(`RenderGraph::importResource`)과 패스 안 전이의 끝 접근. 전이로 세지 않습니다. */
        void seedAccess( const hashed_string& resource, RenderGraphAccess access )
        {
            const auto [it, bNewResource] = _mapResourceToIndex.try_emplace( resource, _listResourceState.size() );
            if ( bNewResource )
            {
                _listResourceState.push_back( { resource, access } );
                return;
            }
            _listResourceState[it->second].second = access;
        }

        /** @brief 실행이 끝난 뒤 자원의 마지막 접근입니다(들인 자원의 끝 상태를 내보낼 때 — 언리얼 `QueueBufferExtraction` 의 끝 접근). 이번 프레임에 보지 않았으면 없음입니다. */
        optional<RenderGraphAccess> findAccess( const hashed_string& resource ) const
        {
            const auto it = _mapResourceToIndex.find( resource );
            if ( it == _mapResourceToIndex.end() )
                return nullopt;
            return _listResourceState[it->second].second;
        }
    };

    /**
     * @class RenderGraph
     * @brief 렌더 패스 사이의 자원 의존 관계를 만들고 위상 정렬로 실행 순서를 정하는 클래스입니다.
     */
    REFLECT( DevReflect )
    class SW_API RenderGraph
    {
    public:
        /**
         * @struct BufferDesc
         * @brief 그래프가 만드는 버퍼(`RenderGraph::createBuffer`)의 모양입니다 — 언리얼 RDG `FRDGBufferDesc` · 유니티 RenderGraph `BufferDesc` 자리다.
         * @details 구조 버퍼(`RHIBufferUsage::Structured`)면 SRV 를, UAV 용도면 UAV 를 함께 만든다. 처음 내용은 정해지지 않는다 — 첫 패스가 쓰고 나서 읽는다.
         */
        struct BufferDesc
        {
            uint32         _elementSize{ 0 };
            uint32         _elementCount{ 0 };
            RHIBufferUsage _usage{ RHIBufferUsage::None };
        };

        /**
         * @struct Node
         * @brief Render Graph 안의 렌더 패스 노드 하나입니다.
         */
        struct Node
        {
            hashed_string                     _name;                            ///< 렌더 패스의 고유 이름(해시)
            vector<hashed_string>             _listInput;                       ///< 입력으로 읽는 자원 해시 목록(쓰기가 아닌 접근)
            vector<hashed_string>             _listOutput;                      ///< 출력으로 만드는 자원 해시 목록(쓰기 접근)
            vector<RenderGraphResourceAccess> _listAccess;                      ///< 선언한 접근 전부 — 전이는 이것에서 추론한다
            RenderGraphPassExecuteFunction    _execute;                         ///< 컴파일된 순서대로 부르는 패스 콜백(선택)
            uint64                            _dispatchedThreadCount{ 0 };      ///< 지난 `executeOnQueues` 에서 이 패스가 디스패치한 컴퓨트 스레드 수(아직 돌지 않았으면 0) — 큐를 고른다(`setMinAsyncThreadCount`)
            uint32                            _payload{ 0 };                    ///< 받는 쪽의 패스 번호 — 패스 문맥(`RenderGraphPassContext::_payload`)으로 그대로 넘긴다
            RHIQueueType                      _queue{ RHIQueueType::Graphics }; ///< 선언한 큐입니다. 비동기 컴퓨트를 지원하지 않는 그래프에서는 그래픽스로 계획한다(`setAsyncComputeSupported`)
            uint8                             _bOverlapsAsync{ 0 };             ///< 앞 그래프의 남은 비동기 결과를 선언 밖으로 읽지 않는다(`allowAsyncOverlap`)
            uint8                             _bSharesListWithNext{ 0 };        ///< 바로 다음 패스와 한 리스트에 기록한다(`keepListWithNextPass`)
        };

        /**
         * @struct ResourceLifetime
         * @brief 리소스 하나의 사용 구간입니다. 처음과 마지막으로 사용한 패스, 읽힘과 쓰임 여부를 가지며 트랜지언트 앨리어싱 계산의 바탕이 됩니다.
         */
        struct ResourceLifetime
        {
            hashed_string _name;
            size_t        _firstPassIndex{ 0 };
            size_t        _lastPassIndex{ 0 };
            uint32        _firstLevel{ 0 }; ///< 처음 쓰는 패스의 레벨 — 같은 레벨은 GPU 에서 겹칠 수 있어 메모리를 나누는 구간은 레벨로 잰다
            uint32        _lastLevel{ 0 };  ///< 마지막으로 쓰는 패스의 레벨
            bool          _bWritten{ false };
            bool          _bRead{ false };
            /// @brief 수명 종류입니다. Transient 가 아니면 구간이 그래프 전체(첫 패스 ~ 마지막 패스)라 다른 자원과 메모리를 나눌 수 없습니다.
            RenderGraphResourceType _type{ RenderGraphResourceType::Transient };
        };

        /** @brief 굳힌 실행 하나입니다(`prepareRun`). 정의는 클래스 뒤에 있다 — 비공개 계획 · 배리어 묶음 형식을 쓴다. */
        struct PreparedRun;

        REFLECT_BODY( DevReflect );
        /** @brief 빈 그래프를 만듭니다. */
        RenderGraph();
        /** @brief 병렬 기록용 커맨드 리스트와 만든 버퍼를 해제합니다. 디바이스가 살아 있을 때 `releaseDeviceResources` 로 먼저 해제해야 합니다. */
        ~RenderGraph();

        /** @brief 복사를 금지합니다. */
        RenderGraph( const RenderGraph& ) = delete;
        /** @brief 대입을 금지합니다. */
        RenderGraph& operator=( const RenderGraph& ) = delete;
        /** @brief 옮기지 않습니다 — 그래프는 렌더러 상태에 붙박이고, 병렬 스크래치 · 버퍼 풀은 생성자가 만든 뒤 늘 있다. */
        RenderGraph( RenderGraph&& ) = delete;
        /** @brief 옮겨 대입하지 않습니다. */
        RenderGraph& operator=( RenderGraph&& ) = delete;

        /**
         * @brief 병렬 기록이 조각마다 가지고 있는 커맨드 리스트와 그래프가 만든 버퍼(`createBuffer`)를 해제합니다. 디바이스를 바꾸거나 해제하기 전에 부릅니다.
         * @details 리스트는 프레임을 넘어 다시 쓴다(프레임마다 래퍼와 백엔드 할당을 하지 않는다).
         *          `clear()` 도 이 함수를 부른다.
         */
        void releaseDeviceResources();

        /**
         * @brief 접근 핸들로 패스를 선언합니다(`{ RenderGraphTextureSRV{ a }, RenderGraphBufferUAV{ b } }`). 쓰기 접근은 출력, 나머지는 입력이다.
         * @details 그래프가 접근에서 전이를 정한다 — 버퍼 · UAV · 간접 인자도 레벨 앞에서 한 묶음으로 나간다(패스 몸통이 손으로 내지 않는다).
         *          비동기 컴퓨트 패스가 첨부 접근(렌더 타깃 · 깊이)을 선언하면 거절한다(그 큐가 받지 않는 상태). 같은 자원을 두 번 적거나 이미 있는 패스 이름이어도 거절한다.
         * @param execute 위상 정렬 순서로 실행할 때 부를 콜백입니다. 바인딩되지 않았으면 건너뜁니다.
         * @param payload 받는 쪽의 패스 번호입니다. 실행 때 `RenderGraphPassContext::_payload` 로 그대로 온다 — 받는 쪽이 이름 해시로 서술을 다시 찾지 않는다.
         */
        bool addPass( const hashed_string& passName, vector<RenderGraphResourceAccess> listAccess, RenderGraphPassExecuteFunction execute = {},
                      RHIQueueType queue = RHIQueueType::Graphics, uint32 payload = 0 );
        /** @brief 들인 자원을 표 @p table 의 등록으로 바꿉니다(첨부 등록 `RenderGraphImportedResourceTable::registerAttachment` 은 그래프의 것이라 빼고) — 프레임 · 뷰마다 실행 앞에 부른다. */
        void importResources( const RenderGraphImportedResourceTable& table );

        /**
         * @brief 이번 실행의 일시 버퍼 @p name 을 선언합니다 — 그래프 안에서 쓰고 버린다(언리얼 `FRDGBuilder::CreateBuffer`, 유니티 `CreateBuffer` 자리). 실제 버퍼는 `allocateBuffers` 가 준다.
         * @details 주인마다(뷰마다) 버퍼를 들지 않는다 — 그래프 하나가 실행마다(뷰마다) 같은 버퍼를 다시 쓰고, 레벨 구간이 겹치지 않는 이름끼리도 나눈다. 프레임 · 그래프를 넘어 읽는 버퍼
         *          (HZB · 컬링 결과)는 여기 두지 않는다 — 주인이 들고 들인다(`importResources`). 선언은 `importResources` 가 비운다(실행마다 다시 선언).
         */
        void createBuffer( const hashed_string& name, const BufferDesc& desc );
        /**
         * @brief 이번 실행이 선언한 일시 버퍼를 마련해 @p table 에 등록합니다(패스 몸통은 `getBuffer` · `getBufferSRV` · `getBufferUAV` 로 받는다). 셋업에서 실행 앞에 부릅니다.
         * @details 못 만든 버퍼는 등록하지 않는다(오류는 남긴다) — 패스 몸통이 `isRegistered` 로 본다. 어느 패스도 선언하지 않은 이름은 만들지 않는다.
         */
        void allocateBuffers( IRHIDevice& device, RenderGraphImportedResourceTable& table );

        /**
         * @brief 이 그래프를 돌릴 디바이스가 비동기 컴퓨트 큐를 갖는지 알립니다(능력 `RHICapabilities::_bAsyncCompute`). 컴파일 전에 부릅니다. 기본은 거짓입니다.
         * @details 거짓이면 AsyncCompute 로 선언한 패스도 그래픽스 큐로 계획한다(같은 순서, 동기화 없음) — 능력 표가 정한 길이지 실패의 대체가 아니다.
         */
        void setAsyncComputeSupported( bool bSupported ) { _bAsyncComputeSupported = bSupported; }
        /**
         * @brief 비동기 묶음을 컴퓨트 큐로 보낼 최소 일의 양(디스패치한 컴퓨트 스레드 수)을 정합니다. 다음 `selectPlanForRegistered` 부터 듭니다. 기본 0 은 묶음을 늘 보낸다.
         * @details 포크 · 조인 값은 묶음의 크기와 무관하게 든다 — 겹쳐서 얻는 시간이 그보다 짧은 프레임은 그래픽스 큐에서 이어 돈다. 양은 묶음에 들 패스들의 지난 실행에서 잰 값의 합이고,
         *          돌지 않은 패스는 0 으로 보아 첫 프레임은 그래픽스 큐에서 돌며 잰다(`ParallelScratch::selectChunks` 가 기록 시간을 재는 방식). 어느 큐든 디스패치 수가 같아 고른 결과가 다음 판정을 바꾸지 않는다.
         *          GPU 시간으로 고르지 않는 까닭: 타임스탬프는 계측을 켠 실행에만 있고, 컴퓨트 큐의 값에는 겹친 그래픽스 일이 섞인다.
         */
        void setMinAsyncThreadCount( uint64 threadCount ) { _minAsyncThreadCount = threadCount; }
        /**
         * @brief 이 그래프 바로 뒤의 그래픽스 일이 선언 없이 읽는 자원을 정합니다. 다음 `selectPlanForRegistered` 부터 큐 계획에 듭니다.
         * @details 비동기 패스가 이 자원을 선언하면 묶음은 포크 직후 조인해야 해 겹칠 일이 없다 — 그 계획은 모두 그래픽스 큐로 돈다(`computeQueuePlan`).
         *          프레임마다 다를 수 있다(입자 라이트를 쓰는 프레임만 라이트 버퍼가 든다). 부르는 쪽이 실행 뒤에 따로 조인하지 않는다.
         */
        void setReadsAfterGraph( const vector<hashed_string>& listResource ) { _listReadAfterGraph = listResource; }
        /** @brief 고른 실행 계획(`selectPlan`)에 컴퓨트 큐로 도는 패스(비동기 묶음)가 있는지입니다. */
        bool hasAsyncBatch() const { return _listPlan.empty() == false && _listPlan[_activePlanIndex]->_bAsyncBatch != 0; }
        /** @brief `executeOnQueues` · `joinPendingAsync` 가 큐 경계마다 부를 함수입니다(GPU 시계가 제출 조각 사이의 유휴를 빼는 데 쓴다). */
        void setQueueBoundary( const RenderGraphQueueBoundaryFunction& boundary ) { _queueBoundary = boundary; }

        /**
         * @brief 남은 비동기 묶음을 그래픽스 큐가 기다리게 하고, 미뤄 둔 들인 자원의 되돌림 전이를 냅니다. 남은 것이 없으면 아무것도 하지 않습니다.
         * @param pOpenList 지금 기록 중인 그래픽스 리스트입니다(닫아 내고 다시 연다). nullptr 이면 그래프의 리스트로 낸다 — 앞서 기록한 리스트를 모두 `executeCommandList` 한 뒤에 부른다.
         */
        void joinPendingAsync( IRHICommandList* pOpenList );
        /** @brief 조인하지 않고 남겨 둔 비동기 묶음이 있는지입니다(`RenderGraphFinalJoin::Deferred`). */
        FUNCTION( TestCallable )
        bool hasPendingAsync() const;
        /** @brief 이 그래프의 실행(`execute` · `executeParallel`)이 @p pProducer 의 남은 비동기 결과를 기다리게 합니다. nullptr 이면 기다리지 않습니다. */
        void setAsyncProducer( RenderGraph* pProducer ) { _pAsyncProducer = pProducer; }
        /** @brief 패스 @p passName 은 앞 그래프의 비동기 결과를 선언 밖으로 읽지 않습니다 — 선언한 접근이 부딪치지 않으면 그 앞에서 조인하지 않는다. 부르지 않은 패스는 늘 조인한다. */
        void allowAsyncOverlap( const hashed_string& passName );
        /**
         * @brief 패스 @p passName 바로 뒤에서는 병렬 기록(`executeParallel`)이 리스트를 가르지 않습니다.
         * @details 렌더 패스를 열어 두는 패스(`IRHIPassCommandList::suspendRenderPass`)에 부른다. 리스트가 갈리면 이어 그리지 못해 타일 메모리에만 사는 첨부가 내용을 잃는다.
         */
        void keepListWithNextPass( const hashed_string& passName );

        /**
         * @brief 큐 계획대로 패스를 기록하고 제출합니다. 그래픽스 패스는 @p graphicsList 에, 비동기 패스는 @p pAsyncList 에 기록한다.
         * @details @p graphicsList 는 열린 채로 받고 열린 채로 돌려준다 — 포크(마지막 패스 뒤 한 번) · 조인에서 닫아 `executeCommandList` 로 넘기고 다시 연다(리스트는 프레임 안 재사용을 받는다).
         *          포크는 `submitAsyncCompute`, 조인은 `waitForAsyncCompute` 다. 묶음이 없으면 @p pAsyncList 가 nullptr 여도 된다.
         *          패스마다 디스패치한 스레드 수를 적어 다음 실행의 큐를 고른다(`setMinAsyncThreadCount`) — 묶음이 없는 프레임도 이것으로 돌려야 잰다.
         *          배리어 추론은 직렬 `execute` 와 같고 레벨 콜백에 그 패스의 리스트를 넘긴다.
         * @param pResumeList 포크를 미룰 때 포크 뒤의 그래픽스 명령을 받을 다른 리스트입니다(`RenderGraphFinalJoin::Deferred` 에서만 쓴다). 주면 포크를 기록만 하고 내지 않은 채 이 리스트를 열어 돌려준다
         *                    (`hasHeldAsyncBatch`) — 큐 제출은 드라이버 안에서 수십 us 를 쓰므로, 부르는 쪽이 다음 그래프를 워커가 기록하는 동안 `submitHeldAsyncBatch` 로 낸다. nullptr 이면 바로 낸다.
         * @return 실행했으면 true 입니다. 묶음이 있는데 비동기 리스트가 없으면 false 이고 아무것도 기록하지 않는다.
         */
        [[nodiscard]] bool executeOnQueues( RenderGraphExecutionContext& context, IRHIDevice& device, IRHICommandList& graphicsList, IRHICommandList* pAsyncList,
                                            RenderGraphFinalJoin finalJoin = RenderGraphFinalJoin::AtEnd, IRHICommandList* pResumeList = nullptr );
        /** @brief 기록했지만 아직 내지 않은 포크가 있는지입니다(`executeOnQueues` 의 @p pResumeList). */
        bool hasHeldAsyncBatch() const;
        /** @brief 미뤄 둔 포크를 냅니다 — 포크 앞의 그래픽스 리스트, 비동기 묶음 차례. 없으면 아무것도 하지 않습니다. 이어 기록한 리스트와 뒤 그래프의 리스트를 내기 앞에 렌더 스레드가 부릅니다. */
        void submitHeldAsyncBatch();

        /**
         * @brief 자원 @p name 의 수명 종류를 선언합니다. 선언하지 않은 이름은 Transient 입니다. 같은 이름을 다시 선언하면 뒤의 것이 이깁니다.
         * @details 컴파일 전에 부릅니다. 순서 추론(간선)은 종류와 무관하다 — 종류는 수명(`getResourceLifetimes`)과 "쓰지 않고 읽는다" 경고만 바꾼다.
         */
        void declareResource( const hashed_string& name, RenderGraphResourceType type ) { _mapResourceType[name] = type; }

        /**
         * @brief 레벨을 기록하기 직전(직렬 경로에서는 패스마다)에 부를 콜백을 등록합니다. 배리어를 발행하는 용도입니다.
         * @details 등록하지 않으면 배리어를 내지 않고 상태만 추적한다. 직렬 경로도 같은 콜백으로 배리어를 받는다.
         */
        void setLevelPrologue( const RenderGraphLevelPrologueFunction& prologue ) { _levelPrologue = prologue; }
        /** @brief 패스마다 그 본문 앞에 부르는 함수입니다(`setPassBarrier`). */
        using PassBarrierFunction = void ( * )( IRHICommandList& cmd );
        /**
         * @brief 패스마다 그 본문 앞에 @p pfn 을 부릅니다. nullptr 이면 부르지 않는다(배포는 늘 nullptr).
         * @details 장벽 누락 찾기(`-gv_serializePasses`, 언리얼 `r.RDG.ImmediateMode` 자리)가 전역 장벽을 건다 — 거는 함수는 개발 구성에만 있다(`SW_DEV_ONLY_FUNCTION`,
         *          `IRHICommandList::fullBarrier`). 켜서 그림이 바뀌면 그래프가 추론한 장벽(`appendPassBarriers`)이 빠진 곳이 있다. 비동기 컴퓨트 큐는 묶지 않는다(`-gv_asyncCompute=0`).
         */
        void setPassBarrier( PassBarrierFunction pfn ) { _pfnPassBarrier = pfn; }

        /**
         * @brief 렌더 패스 사이의 의존성을 검사하고 위상 정렬합니다.
         * @return 성공하면 true 입니다.
         */
        [[nodiscard]] bool compile();

        /**
         * @brief 컴파일된 위상 순서로 패스 콜백을 실행합니다.
         * @details 패스마다 필요한 상태 전이를 추론해서 레벨 콜백에 넘긴 뒤 패스를 부른다.
         *          실행 순서가 비어 있으면 compile() 을 한 번 시도한다.
         * @param context 실행 중 자원 상태를 관리하는 임시 메모리 컨텍스트입니다.
         * @param pCmdList (선택) 배리어를 기록할 커맨드 리스트입니다. 직렬 경로에서는 패스가 기록하는 리스트와
         *                 같은 것을 넘겨야 합니다. 배리어가 그 패스 바로 앞에 들어가야 하기 때문입니다.
         *                 nullptr 이어도 추론한 전이는 레벨 콜백에 넘깁니다. 기록할 리스트가 없으므로 받는 쪽이
         *                 기록하지 않을 뿐입니다(GPU 없는 테스트가 추론만 따로 볼 수 있습니다).
         * @return 실행에 성공하면 true 입니다. 사이클이 있거나 컴파일에 실패하면 false 입니다.
         */
        [[nodiscard]] bool execute( RenderGraphExecutionContext& context, IRHICommandList* pCmdList = nullptr );

        /**
         * @brief 실행 차례를 이어진 조각으로 나눠 워커가 조각마다 커맨드 리스트 하나에 동시에 기록하고, 조각 차례대로 제출합니다.
         * @details 조각은 레벨 경계를 넘는다. 무엇을 어느 상태로 받는지 · 누가 먼저 쓰는지는 계획이 정했고(`markFirstWrites`), 조각 사이의 실제 상태는 제출할 때 RHI 가 맞춘다
         *          (`IRHIDevice::setParallelRecording`). 그래서 조각 수와 기록 순서가 달라도 GPU 가 보는 패스 차례와 상태 전이는 직렬과 같다(언리얼 RDG `FParallelPassSet` 자리).
         * @param context 실행 중 자원 상태를 관리하는 임시 메모리 컨텍스트입니다.
         * @param taskManager 백그라운드 태스크 매니저입니다.
         * @param device RHI 디바이스입니다(커맨드 리스트 생성과 제출에 씁니다). 병렬 기록을 못 하는 디바이스면 모든 패스를 리스트 하나에 이어 기록해 냅니다.
         * @param clock 패스 기록 시간을 재는 시계입니다. 지난 실행에서 잰 시간이 조각을 정하고, 나눠서 줄지 않으면 리스트 하나에 이어 기록합니다. 테스트가 제 시계로 판정을 정합니다.
         * @param callerJob 묶여 있으면 워커가 기록하는 동안 부른 스레드가 하는 일입니다(`recordOnWorkers`). 이 그래프의 첫 제출보다 먼저 끝난다. 낼 것 없이 돌아오면(실패 · 빈 계획) 부르지 않는다.
         * @return 실행에 성공하면 true 입니다.
         */
        [[nodiscard]] bool executeParallel( RenderGraphExecutionContext& context, TaskSubsystem& taskManager, IRHIDevice& device, ClockReference clock = ClockReference::realTime(),
                                            const Delegate<void()>& callerJob = {} );
        /**
         * @brief `executeParallel` 의 앞 절반입니다 — 조각을 고르고 리스트를 마련해, 조각마다의 기록 일감을 @p inoutListRecord 뒤에 더합니다. 기록 · 제출은 하지 않는다.
         * @details 다른 실행의 일감(굳힌 뷰의 `recordRun`)과 한 묶음으로 `recordOnWorkers` 에 넘길 때 쓴다. 이미 든 일감 수만큼 스레드가 쓰인다고 보고 조각 수를 고른다.
         *          굳힌 실행을 모두 준비한 뒤 마지막에 부른다 — 조각은 그래프의 고른 계획 · 들인 자원을 사본 없이 읽으므로, `submitParallel` 까지 그래프로 다른 실행을 준비하지 않는다.
         * @return 준비했으면 true 입니다. 컴파일 · 리스트 만들기에 실패하면 false 이고 일감을 더하지 않는다. 병렬 기록을 하는 디바이스에만 부른다.
         */
        [[nodiscard]] bool prepareParallel( RenderGraphExecutionContext& context, const TaskSubsystem& taskManager, IRHIDevice& device, vector<Delegate<void()>>& inoutListRecord,
                                            ClockReference clock = ClockReference::realTime() );
        /** @brief 기록이 끝난 조각을 조각 차례대로 제출하고 조각마다의 자원 상태를 @p context 에 잇습니다(`executeParallel` 의 뒤 절반). 앞서 돌 실행의 리스트를 모두 낸 뒤에 부른다. */
        void submitParallel( RenderGraphExecutionContext& context, IRHIDevice& device );

        /**
         * @brief 고른 계획과 들인 자원(`selectPlan` · `importResources` 의 결과)을 @p outRun 에 굳힙니다 — 그 뒤 그래프가 다음 실행을 준비해도 이 실행은 바뀌지 않는다. 컴파일하지 못했으면 false 입니다.
         * @details 같은 그래프를 여러 번(뷰마다) 돌리는 쪽이 준비는 차례로 하고 기록(`recordRun`)만 스레드마다 나눌 때 쓴다. 컴파일한 노드 · 계획은 공유하고 실행마다 바뀌는 것만 사본이다.
         *          일시 버퍼(`allocateBuffers`)는 실행들이 같은 칸을 나눈다 — 굳힌 실행이 있는 동안 더 큰 버퍼를 청하면 앞 실행의 핸들이 풀리므로, 부르는 쪽이 처음부터 가장 큰 크기로 청한다.
         */
        [[nodiscard]] bool prepareRun( PreparedRun& outRun );
        /** @brief 굳힌 실행이 앞 그래프의 남은 비동기 결과를 읽으면 조인합니다(`setAsyncProducer`). 앞서 기록한 리스트를 모두 낸 뒤, 이 실행의 리스트를 내기 앞에 부른다. */
        void joinAsyncBeforeRun( const PreparedRun& run );
        /**
         * @brief 굳힌 실행을 열린 리스트 @p list 에 차례로 기록합니다. 그래프는 읽기만 하고 바꾸는 것은 인자뿐이라, 실행마다 다른 스레드가 동시에 부를 수 있다.
         * @details 패스 차례 · 배리어는 `execute` 와 같은 함수(`recordPlan`)가 정한다. 비동기 결과는 조인하지 않는다 — 내기 앞의 `joinAsyncBeforeRun` 몫이다.
         */
        void recordRun( PreparedRun& run, RenderGraphExecutionContext& context, IRHICommandList& list ) const;
        /**
         * @brief 기록 일감 @p listRecord 를 워커와 나눠 하고 모두 끝날 때까지 기다립니다. 일감마다 자기 리스트를 열고 닫는다.
         * @details 부른 스레드는 워커가 아직 집지 않은 일감을 이어서 하고, 남이 기록 중인 일감만 기다린다. 기다리는 동안 다른 태스크를 돕지 않는다 — 긴 태스크(물리 · 오디오) 하나를 집으면 그만큼
         *          제출이 늦는다.
         *          이 동안 디바이스는 병렬 기록 구간이다(`IRHIDevice::setParallelRecording`) — 자원 등록 · 해제가 없고, 여기서 연 리스트는 자원 상태를 제 사본에서 움직인다. 제출은 부르는 쪽이
         *          일감 차례대로 한다(제출 차례가 GPU 차례라, 기록이 어느 순서로 끝나든 결과가 같다).
         * @param callerJob 묶여 있으면 부른 스레드가 제 몫의 기록보다 먼저 한 번 합니다 — 기록과 겹쳐도 되지만 렌더 스레드만 할 수 있는 일(앞서 닫은 리스트의 제출)이다. 병렬 기록 구간이라 여기서 리스트를 열거나
         *                   자원을 등록하지 않는다. 돌아올 때는 늘 끝나 있다.
         */
        static void recordOnWorkers( TaskSubsystem& taskManager, IRHIDevice& device, const vector<Delegate<void()>>& listRecord, const Delegate<void()>& callerJob = {} );

        /**
         * @brief 패스 상태 @p listPassState(패스 번호 `addPass` 의 payload 마다 하나, 0 이 아니면 이번 실행에서 빠진다)의 실행 계획이 이미 있으면 고르고 true 입니다.
         * @details 뷰마다 꺼진 효과 · 그릴 것 없는 패스가 다르다 — 계획은 그 조합마다 한 번 만들어 두고 다시 쓴다(`addPlan`, 상한을 넘으면 가장 오래 고르지 않은 것 하나를 버린다). 고른 계획은 다음에 고를 때까지 `execute` · `executeParallel` · `executeOnQueues` 가 쓴다.
         *          모두 0 이면 컴파일한 전체 계획이다. 컴파일하지 않은 그래프는 true 다(실행이 컴파일하며 전체 계획을 고른다).
         */
        [[nodiscard]] bool selectPlan( const vector<uint8>& listPassState );
        /**
         * @brief 패스 상태 @p listPassState 의 실행 계획을 만들어 고릅니다(`selectPlan` 이 false 일 때).
         * @details 빠진 패스는 기록도 전이도 하지 않는다 — 켜진 패스의 레벨은 전체 계획의 것을 그대로 쓴다(레벨 순서가 간선과 트랜지언트 앨리어싱 계획의 근거라 다시 정렬하지 않는다).
         * @param mapForward 빠진 패스의 출력 이름 → 이번 실행에서 그 이름이 가리키는 이름입니다(꺼진 효과의 원본, 빈 이름이면 아무것도 없다). 켜진 패스의 텍스처 읽기는 가리키는 이름의
         *        읽기가 된다 — 원본의 읽기 전이를 빠진 패스의 선언이 아니라 읽는 패스가 낸다. 한 레벨에서 같은 자원을 다르게 읽게 되면 레벨을 둘로 가른다(서로 간선이 없어 어느 순서든 맞다).
         */
        void addPlan( const vector<uint8>& listPassState, const unordered_map<hashed_string, hashed_string>& mapForward );
        /**
         * @brief 쓰기 자원이 모두 @p table 에 등록되지 않은 패스를 뺀 계획을 고릅니다(없으면 만든다). 패스의 payload 는 패스마다 달라야 합니다.
         * @details 주인은 이번 프레임에 일이 있는 자원만 등록한다 — 등록 조건이 곧 실행 조건이라 그런 패스는 기록할 것이 없다(언리얼 RDG 의 패스 컬링 자리).
         *          Transient 자원을 쓰거나 쓰기가 없는 패스는 빼지 않는다. 고른 계획의 큐는 지금의 `setReadsAfterGraph` 목록과
         *          지난 실행의 일의 양(`setMinAsyncThreadCount`)에 맞춘다 — 둘 다 계획을 새로 짓지 않는다.
         */
        void selectPlanForRegistered( const RenderGraphImportedResourceTable& table );
        /**
         * @brief 고른 실행 계획(`selectPlan`)의 패스를 실행 차례로 @p visit( 노드, 이 계획의 접근, 이 계획의 큐 ) 에 넘깁니다. 컴파일 전이면 아무것도 넘기지 않습니다.
         * @details 계획의 접근은 꺼진 효과의 읽기가 원본 이름으로 바뀐 것이고, 큐는 노드가 선언한 큐와 다를 수 있다(`QueueStep`). 실행과 같은 입력으로 세려면(그래프 그림의 전이 수) 노드의 선언 대신 이것을 본다.
         */
        template <typename TVisit>
        void forEachActivePlanPass( TVisit&& visit ) const
        {
            if ( _listPlan.empty() )
                return;
            const Plan& plan      = *_listPlan[_activePlanIndex];
            size_t      stepIndex = 0;
            for ( const vector<PlanPass>& listLevelPass : plan._listLevel )
            {
                for ( const PlanPass& planPass : listLevelPass )
                {
                    visit( _listNode[planPass._nodeIndex], planPass._listAccess, plan._listQueueStep[stepIndex++]._queue );
                }
            }
        }
        /** @brief 실행 시작에 문맥을 비우고 들인 버퍼의 처음 접근을 심습니다. 실행 밖에서 전이를 세는 쪽(`RenderGraphSnapshot`)도 같은 시작점을 쓴다. */
        void beginExecution( RenderGraphExecutionContext& context ) const;

        /** @brief 컴파일된 위상 정렬 패스의 실행 순서입니다(컴파일이 레벨을 차례로 편 것 — 순서의 원본은 `getExecutionLevels` 하나다). 컴파일 전이면 비어 있습니다. */
        const vector<hashed_string>& getExecutionOrder() const { return _listExecutionOrder; }
        /** @brief 컴파일된 패스 수입니다(`getExecutionOrder().size()` 와 같다). 컴파일 전이면 0 입니다. */
        uint32 getCompiledPassCount() const { return static_cast<uint32>( _listExecutionOrder.size() ); }

        /**
         * @brief 컴파일된 실행 순서를 의존성 레벨 단위로 묶어 반환합니다.
         * @details 같은 레벨 안의 패스들은 서로 입출력 의존이 없어(Kahn 위상 정렬의 같은 BFS 레벨) 배리어를 레벨 앞에 한 번만 낸다. 레벨 사이에는 GPU 순서를 지켜야 한다.
         *          실행 순서의 유일한 원본이다(레벨을 차례로 이은 것이 실행 순서이고 `executeParallel` 의 제출 순서다).
         */
        const vector<vector<hashed_string>>& getExecutionLevels() const { return _listCompiledLevel; }

        /** @brief 그래프의 전체 패스 노드 수를 반환합니다. */
        uint32 getNodeCount() const { return static_cast<uint32>( _listNode.size() ); }
        /** @brief 이름 @p passName 의 패스 노드입니다. 없으면 nullptr 입니다(그래프 그림 `RenderGraphSnapshot` 이 선언한 접근을 읽는다). */
        const Node* findNode( const hashed_string& passName ) const;
        /** @brief `importResource` 로 들인 자원과 처음 접근입니다(등록 순서). */
        const vector<RenderGraphResourceAccess>& getImportedResources() const { return _listImportedResource; }

        /**
         * @brief 각 리소스의 수명(처음부터 마지막으로 사용한 패스 인덱스까지)입니다. compile() 이 계산해 둔 값을 반환합니다.
         * @details compile() 이 채우면서 `computeResourceLifetimes` 가 쓰이지 않는 자원과 쓰인 적 없는 자원을 그 자리에서 검사한다.
         *          수명은 그래프의 산출물이다.
         */
        const vector<ResourceLifetime>& getResourceLifetimes() const { return _listResourceLifetime; }
        /** @brief 리소스 하나의 수명입니다. 그래프가 모르는 이름이면 nullptr 입니다. */
        const ResourceLifetime* findResourceLifetime( const hashed_string& name ) const;

        /** @brief 모든 패스와 컴파일 상태를 초기화합니다. */
        void clear();

    private:
        /**
         * @struct QueueStep
         * @brief 실행 계획의 패스 하나가 도는 큐입니다(`RenderGraph::computeQueuePlan` 이 정하고 실행 · `forEachActivePlanPass` 가 읽는다, 계획의 실행 차례와 같은 번호).
         * @details AsyncCompute 로 선언한 패스 가운데 그래프 안의 뒤 그래픽스 패스와 같은 자원을 선언하지 않는 것만 컴퓨트 큐로 계획하고, 그것들이 한 묶음(컴퓨트 리스트 하나)이다.
         *          묶음은 그래프의 마지막 패스 뒤에 한 번 포크해 다음 그래프(뷰 그래프)의 드로우와 겹치고, 조인은 `RenderGraphFinalJoin` 이 정한다.
         *          자원을 나누는 패스는 그래픽스 큐로 계획한다 — 그래프 안에서 조인하면 겹칠 상대가 같은 그래프의 컴퓨트 디스패치(UAV 배리어가 이어진다)뿐이고 큐 왕복만 남는다.
         *          묶음이 그래프 직후에 읽히는 자원(`RenderGraph::setReadsAfterGraph`)에 닿으면 포크하자마자 조인해야 하므로 그 계획은 모두 그래픽스 큐로 돈다.
         *          NVIDIA 는 그래픽스 큐의 컴퓨트와 비동기 큐의 컴퓨트를 겹치지 말고 큐 제출 수를 줄이라고 한다(https://developer.nvidia.com/blog/vulkan-dos-donts/ ·
         *          https://developer.nvidia.com/blog/advanced-api-performance-async-compute-and-overlap/ — 두 큐가 함께 WFI 를 내면 일이 서로 동기화된다).
         *          언리얼 RDG 가 컬링한 뒤 남은 패스로 AsyncCompute 의 포크 · 조인 지점을 정하는 자리다(`FRDGPass::CrossPipelineProducer`).
         */
        struct QueueStep
        {
            RHIQueueType _queue{ RHIQueueType::Graphics };
            uint8        _bAsyncCandidate{ 0 }; ///< 묶음에 들 수 있다 — 일의 양이 `setMinAsyncThreadCount` 에 닿은 프레임만 컴퓨트 큐로 간다(`selectAsyncQueue`)
        };

        /** @brief 접근 @p listAccess 가 남은 비동기 묶음과 부딪치는지입니다(같은 자원이고 둘 다 같은 읽기가 아니면). */
        bool hasPendingAsyncConflict( const vector<RenderGraphResourceAccess>& listAccess ) const;
        /** @brief 컴파일해 둔 순서가 있으면 true 입니다(컴파일하지 않았거나 마지막 컴파일이 실패하면 false). */
        bool isCompiled() const { return _listCompiledLevel.empty() == false; }
        /**
         * @brief 그래프 밖에서 사는 자원(GPUScene 컬링 인자 · HZB · 라이트 그리드 · 입자)을 처음 접근 @p initialAccess 로 들입니다 — 언리얼 `RegisterExternalBuffer` 자리.
         * @details 처음 접근이 곧 끝 접근이다 — 실행이 끝에 다른 접근으로 남은 자원을 되돌린다(언리얼 RDG 외부 자원의 끝 접근 `SetBufferAccessFinal` 자리).
         *          버퍼는 처음 접근을 추적 상태로 심는다 — 첫 사용이 같은 접근이면 전이가 없고, UAV 로 이어지면 UAV 배리어다. 텍스처는 심지 않는다: 새로 만든 텍스처의 레이아웃은
         *          백엔드만 안다(DX12 COMMON · Vulkan UNDEFINED) — 첫 사용은 늘 전이를 요구하고 같은 상태면 백엔드가 건너뛴다.
         *          수명 종류는 선언하지 않았으면 External 로 선언된다(Persistent 로 선언한 자원은 그대로).
         */
        FUNCTION( TestCallable )
        void importResource( const hashed_string& name, RHIViewableType type, RenderGraphAccess initialAccess );
        /** @brief 남은 비동기 묶음이 자원 @p name 을 쓰거나 읽는지입니다. */
        FUNCTION( TestCallable )
        bool isPendingResource( const hashed_string& name ) const;
        /** @brief 자원의 선언한 수명 종류입니다. 선언하지 않았으면 Transient 입니다. */
        FUNCTION( TestCallable )
        RenderGraphResourceType getResourceType( const hashed_string& name ) const;

    private:
        /** @brief 병렬 기록이 프레임마다 다시 쓰는 데이터입니다(편 패스 목록과 조각마다의 커맨드 리스트). 완전한 타입은 cpp 에만 있습니다. */
        struct ParallelScratch;
        /** @brief 레벨 하나(직렬이면 패스 하나) 앞에 낼 배리어 묶음입니다. 기록하는 스레드마다 제 것을 쓰고 용량을 다시 쓴다. */
        struct BarrierBatch
        {
            vector<RenderGraphBarrier>           _listBarrier;
            unordered_map<hashed_string, size_t> _mapBarrierIndex; ///< 자원 이름 → `_listBarrier` 번호(묶음 안의 중복을 없앤다)
            /// @brief 지금 기록하는 패스가 패스 안 전이(`RenderGraphPassContext::transition`)로 옮긴 접근, 옮긴 차례(같은 자원은 뒤의 것이 끝 접근)입니다. 패스마다 비운다.
            vector<RenderGraphResourceAccess> _listExitAccess;

            void clear()
            {
                _listBarrier.clear();
                _mapBarrierIndex.clear();
            }
        };
        /** @brief 일시 버퍼의 선언과 실제 버퍼 칸입니다. 완전한 타입은 cpp 에만 있습니다. */
        struct BufferPool;
        /** @brief 큐 실행의 상태(묶음의 신호, 조인하지 않고 남긴 묶음)입니다. 완전한 타입은 cpp 에만 있습니다. */
        struct QueueState;
        /** @brief 실행 계획의 패스 하나입니다 — 노드와 이 계획에서의 접근(꺼진 효과의 출력은 원본 이름으로 바뀐다). */
        struct PlanPass
        {
            size_t                            _nodeIndex{ 0 };
            vector<RenderGraphResourceAccess> _listAccess;
        };
        /** @brief 패스 상태 조합 하나의 실행 계획입니다. */
        struct Plan
        {
            vector<uint8>            _listPassState; ///< 이 계획의 패스 상태(`selectPlan`)
            vector<vector<PlanPass>> _listLevel;     ///< 돌 패스가 있는 레벨만
            /// @brief 큐 계획(레벨을 편 차례 번호)과 컴퓨트 큐로 도는 패스가 있는지입니다(`computeQueuePlan`).
            vector<QueueStep>     _listQueueStep;
            vector<hashed_string> _listReadAfterGraph; ///< 큐 계획을 짤 때의 `setReadsAfterGraph` 목록 — 지금 목록과 다르면 다시 짠다
            uint8                 _bAsyncBatch{ 0 };
        };

        /**
         * @brief 패스 하나의 접근 @p listAccess 가 필요로 하는 전이를 @p inoutBatch 에 추가합니다.
         * @details 같은 레벨 안에서 한 자원을 읽기와 쓰기로 동시에 요구할 일은 없다. compile() 이
         *          RAW/WAW 엣지로 그런 패스들을 다른 레벨로 갈라 놓기 때문이다. 그래도 들어오면 쓰기를
         *          택한다(더 강한 상태다). 이미 그 상태인 자원은 아예 넣지 않는다.
         */
        static void appendPassBarriers( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listAccess, BarrierBatch& inoutBatch );
        /** @brief 자원 하나를 접근 @p access 로 요구합니다. 같은 자원을 여러 패스가 요구해도 레벨의 배리어는 한 번만 냅니다(읽기와 쓰기가 겹치면 쓰기를 남깁니다). */
        static void requestBarrier( RenderGraphExecutionContext& context, const RenderGraphResourceAccess& access, BarrierBatch& inoutBatch );
        /**
         * @brief 패스 하나를 열린 리스트 @p pCmdList 에 기록하고(열고 닫지 않는다) 패스가 안에서 옮긴 자원의 끝 접근을 추적 상태로 잇습니다. 직렬 · 병렬 · 큐 실행이 모두 이 한 함수로 패스 문맥을 만든다.
         * @param listAccess 이번 계획의 접근이다.
         * @param batch 이 스레드의 배리어 묶음입니다(끝 접근 목록을 다시 쓴다).
         */
        void recordPassBody( RenderGraphExecutionContext& context, const Node& node, const vector<RenderGraphResourceAccess>& listAccess, BarrierBatch& batch, IRHICommandList* pCmdList ) const;
        /** @brief 문맥을 비우고 들인 자원 @p listImported 의 버퍼 처음 접근을 심습니다. */
        static void seedImportedAccesses( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listImported );
        /**
         * @brief 제 리스트에 따로 기록하는 실행(조각 · 굳힌 실행)을 엽니다 — 문맥을 비우고, 리스트 뒤에서 쓸 읽기 접근 들인 버퍼를 들인 접근으로 @p list 에 요청합니다.
         * @param forEachPass `visit( listAccess, offset )` 를 실행 차례로 리스트의 마지막 패스까지 부른다. offset 은 리스트의 첫 패스에서 0, 앞 패스는 음수다.
         * @details 병렬 기록 리스트는 첫 전이를 시작 상태로 받는다(`RHIListTrackedState`). 장면을 그리는 패스는 컬링 인자 · 가시 목록을 선언하지 않고 들인 접근에 기대어 그리므로,
         *          요청하지 않으면 같은 리스트가 뒤에 UAV 로 옮기는 전이가 시작 상태로 삼켜져 앞의 간접 그리기가 UAV 상태에서 돈다.
         */
        template <typename FnForEachPass>
        void beginSeparateList( const vector<RenderGraphResourceAccess>& listImported, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList& list,
                                FnForEachPass&& forEachPass ) const;
        /** @brief @p outBatch 를 비우고, 처음 접근과 다른 접근으로 남은 들인 자원 @p listImported 를 되돌리는 전이를 모읍니다(마지막 패스 뒤). */
        static void collectReturnBarriers( RenderGraphExecutionContext& context, const vector<RenderGraphResourceAccess>& listImported, BarrierBatch& outBatch );
        /** @brief 레벨 @p level 의 패스 @p passIndex 가 자원을 읽거나 썼음을 수명 표에 적습니다. 처음 보는 자원이면 항목을 만듭니다. */
        void touchResourceLifetime( const hashed_string& resource, size_t passIndex, uint32 level, bool bWritten );
        /** @brief 추려 낸 배리어를 레벨 콜백에 넘깁니다. 콜백이 없거나 낼 것이 없으면 아무 일도 하지 않습니다. */
        void issueBarriers( const RenderGraphExecutionContext& context, const BarrierBatch& batch, IRHICommandList* pCmdList ) const;
        /** @brief 컴파일 산출물(레벨 · 큐 계획 · 실행 계획)을 비웁니다. `compile` 의 시작과 `clear` 가 함께 쓴다. */
        void resetCompiledState();
        /** @brief 그래픽스 리스트를 잘라 내고 `QueueState::_batchPoint` 를 기다린 뒤 다시 엽니다(경계 함수를 앞뒤에서 부른다). */
        void joinSyncPoints( IRHIDevice& device, IRHICommandList& graphicsList );
        /** @brief 경계 함수가 있으면 부릅니다. */
        void notifyQueueBoundary( IRHICommandList& cmd, RenderGraphQueueBoundary boundary );
        /** @brief 앞 그래프의 남은 비동기 결과를 패스 @p planPass 앞에서 기다려야 하는지입니다(`setAsyncProducer`). */
        bool needsAsyncJoin( const PlanPass& planPass ) const;
        /**
         * @brief 패스 하나를 @p pList 에 이어 기록합니다 — 배리어 비우기, 모으기, 내기, 몸통 기록, 끝 접근 잇기.
         * @details 배리어는 패스가 기록하는 것과 같은 리스트에 들어가야 해 레벨처럼 앞으로 몰지 않는다(`execute` · `executeOnQueues`).
         */
        void recordPassSerial( RenderGraphExecutionContext& context, const PlanPass& pass, BarrierBatch& batch, IRHICommandList* pList ) const;
        /**
         * @brief 계획 @p plan 의 패스를 차례로 @p pList 에 기록하고 들인 자원 @p listImported 를 되돌립니다(`execute` · `recordRun`).
         * @param pJoinProducer 남은 비동기 결과를 처음 읽는 패스 앞에서 조인할 앞 그래프입니다. nullptr 이면 조인하지 않습니다(워커가 기록하는 실행 — 큐에 내는 일이라 렌더 스레드만 한다).
         */
        void recordPlan( const Plan& plan, const vector<RenderGraphResourceAccess>& listImported, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList* pList,
                         RenderGraph* pJoinProducer ) const;
        /** @brief compile() 끝에서 리소스 수명을 채우고, 쓰이지 않는 자원과 쓰인 적 없는 자원을 로그로 알립니다. */
        void computeResourceLifetimes();
        /** @brief 같은 레벨에서 한 자원을 다른 읽기 접근으로 읽는 패스가 있으면 오류를 남기고 false 입니다(레벨 배리어는 자원마다 하나다). */
        [[nodiscard]] bool validateLevelReadAccesses() const;
        /** @brief 계획 @p plan 의 도는 패스로 큐 계획(패스마다의 큐 · 묶음이 있는지)을 채웁니다. `compile` · `addPlan` 과, `setReadsAfterGraph` 목록이 바뀐 `selectPlanForRegistered` 가 부릅니다. */
        void computeQueuePlan( Plan& plan ) const;
        /** @brief 계획 @p plan 의 묶음 후보(`QueueStep::_bAsyncCandidate`)를 지난 실행의 일의 양에 따라 모두 컴퓨트 큐로 보내거나 모두 그래픽스 큐에 둡니다. */
        void selectAsyncQueue( Plan& plan ) const;
        /** @brief 계획 @p plan 의 쓰기마다 그 자원의 첫 쓰기인지 적습니다(`RenderGraphResourceAccess::_bFirstWrite`). 빠진 패스가 있으면 다음 쓰기가 첫 쓰기다. */
        static void markFirstWrites( Plan& plan );
        /** @brief 병렬 실행을 시작합니다 — 컴파일을 확인하고 문맥을 비운 뒤 패스를 폅니다(`collectPassEntries`). 컴파일하지 못했으면 false 입니다. */
        [[nodiscard]] bool beginParallel( RenderGraphExecutionContext& context, ClockReference clock );
        /** @brief 고른 계획을 실행 차례로 펴 병렬 스크래치에 적습니다(패스마다 레벨 · 지난 기록 시간 칸, 비동기 결과를 기다릴 자리). */
        void collectPassEntries();
        /** @brief 고른 조각마다 커맨드 리스트를 마련합니다(디바이스가 바뀌면 지난 것을 놓는다). 하나라도 못 만들면 false 이고 아무것도 기록하지 않습니다. */
        [[nodiscard]] bool prepareRecordChunks( IRHIDevice& device );
        /** @brief 편 패스 [@p firstEntry, @p lastEntry) 를 열린 @p list 에 레벨마다 배리어 → 패스 차례로 기록합니다. 조각마다 다른 스레드가 부른다 — 바꾸는 것은 인자와 그 패스의 칸뿐이다. */
        void recordEntries( size_t firstEntry, size_t lastEntry, RenderGraphExecutionContext& context, BarrierBatch& batch, IRHICommandList& list ) const;
        /** @brief 조각이 하나일 때 — 모든 패스를 리스트 하나에 이어 기록해 냅니다. */
        void recordAndSubmitSerial( RenderGraphExecutionContext& context, IRHIDevice& device );
        /** @brief 고른 조각마다의 기록 일감을 @p inoutListRecord 뒤에 더합니다. */
        void appendRecordTasks( const RenderGraphExecutionContext& context, vector<Delegate<void()>>& inoutListRecord );

    private:
        vector<Node> _listNode;
        /** @brief 컴파일한 실행 순서입니다 — 의존성 레벨 단위로 묶었고 레벨을 차례로 이은 것이 실행 순서입니다. */
        vector<vector<hashed_string>> _listCompiledLevel;
        /** @brief `_listCompiledLevel` 을 편 것입니다. 컴파일이 한 번 적는다 — 프레임마다 읽는 쪽(개발 기록)이 사본을 만들지 않는다. */
        vector<hashed_string> _listExecutionOrder;

        /// @brief 실행 계획들입니다. 0 번이 전체 계획(컴파일 결과)이고 나머지는 `addPlan` 이 더한다(뒤일수록 최근에 고른 것). 컴파일 · 비우기가 버린다. 굳힌 실행(`PreparedRun`)이 함께 쥐어, 상한을 넘겨
        /// 버려도 기록 중인 계획은 산다.
        vector<shared_ptr<Plan>> _listPlan;
        size_t                   _activePlanIndex{ 0 };

        // 핫패스에서 할당하지 않기 위한 캐시
        unordered_map<hashed_string, size_t> _mapNameToIndex;
        /// @brief `selectPlanForRegistered` 가 프레임마다 다시 채우는 패스 상태입니다.
        vector<uint8> _listScratchRegisteredState;

        /// @brief 레벨(직렬이면 패스)을 기록하기 직전에 부르는 콜백입니다. setLevelPrologue 를 참고하세요.
        RenderGraphLevelPrologueFunction _levelPrologue;
        PassBarrierFunction              _pfnPassBarrier{ nullptr }; ///< 패스마다 본문 앞에 부른다(`setPassBarrier`)
        BarrierBatch                     _barrierBatch;              ///< 렌더 스레드가 이어 기록할 때 쓰는 배리어 묶음(워커는 조각의 것을 쓴다)
        unique_ptr<ParallelScratch>      _pParallelScratch;
        unique_ptr<BufferPool>           _pBufferPool;
        /// @brief compile() 이 계산한 리소스 수명입니다(처음과 마지막 사용 패스, 읽힘과 쓰임 여부).
        vector<ResourceLifetime>             _listResourceLifetime;
        unordered_map<hashed_string, size_t> _mapResourceLifetimeIndex;
        /// @brief `declareResource` 가 적은 수명 종류입니다. 없는 이름은 Transient 입니다.
        unordered_map<hashed_string, RenderGraphResourceType> _mapResourceType;
        /// @brief `importResource` 가 들인 자원과 처음 접근입니다(등록 순서).
        vector<RenderGraphResourceAccess> _listImportedResource;
        /// @brief 이 그래프 바로 뒤의 그래픽스 일이 선언 없이 읽는 자원입니다(`setReadsAfterGraph`).
        vector<hashed_string>            _listReadAfterGraph;
        unique_ptr<QueueState>           _pQueueState;
        RenderGraphQueueBoundaryFunction _queueBoundary;
        RenderGraph*                     _pAsyncProducer{ nullptr };       ///< 이 그래프의 패스가 결과를 읽을 수 있는 앞 그래프(`setAsyncProducer`)
        uint64                           _minAsyncThreadCount{ 0 };        ///< `setMinAsyncThreadCount`
        bool                             _bAsyncComputeSupported{ false }; ///< NOLINT(sw-bool-flag): 그래프 하나에 하나뿐인 설정이다
    };

    /**
     * @struct RenderGraph::PreparedRun
     * @brief 그래프 실행 하나가 바꾸거나 쥐는 것입니다 — 고른 계획, 들인 자원 사본, 배리어 묶음. 뷰마다 하나씩 두면 같은 그래프를 여러 스레드가 동시에 기록한다(`recordRun`).
     */
    struct RenderGraph::PreparedRun
    {
        shared_ptr<const Plan>            _pPlan;
        vector<RenderGraphResourceAccess> _listImportedResource; ///< 굳힌 때의 `getImportedResources`
        BarrierBatch                      _barrierBatch;
    };
} // namespace sw
