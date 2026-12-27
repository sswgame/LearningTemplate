/**
 * @file PassExecutorRegistration.h
 * @brief 실행 원형의 등록 줄(원형 이름 → 기록 함수)과 원형이 받는 문맥 둘(뷰 패스 · 프레임 패스)입니다.
 * @details 패스 종류 표(`RenderPassKindInfo`)는 파이프라인 층의 데이터라 실행기를 모른다. 그래서 종류의 줄은 원형 이름만 적고(`RenderPassKindInfo::getExecutorName`),
 *          이름과 함수의 짝은 원형의 .cpp 가 파일 범위 정적 객체 하나로 올린다:
 * @code
 *     void recordSepiaPass( const ViewPassExecuteContext& pass ) { ... }
 *     const ViewPassExecutorRegistration s_sepiaExecutor{ "Sepia", &recordSepiaPass };
 * @endcode
 *          새 원형은 새 .cpp 하나이고 실행기(`FrameRecorder` · `FramePassRecorder`)의 선언 · 표를 고치지 않는다. 실행기 파일에 남은 원형(멤버 함수)도 같은 등록부에 그 파일이 올린다.
 *          원형이 쓰는 실행기의 일은 문맥이 낸다 — 실행기 멤버는 private 그대로다. 겹친 이름(대소문자 무시)은 등록 때 멈춘다(뒤 원형을 조용히 가리지 않는다).
 *          조회는 종류의 줄이 적은 이름의 해시를 원형 수만큼 견주고, 해시가 맞은 줄에서 글을 한 번 확인한다. 등록부는 정적 초기화에서만 바뀌고 기록 스레드는 읽기만 한다.
 *          줄이 적은 이름이 등록부에 없으면 `find` 가 nullptr 를 돌려주고 실행기가 오류로 멈춘다. 단위 테스트(`PassKindExecutorTest`)가 배포 표의 모든 종류를 GPU 없이 본다.
 *          언리얼은 패스를 `GraphBuilder.AddPass` 람다로, 유니티 SRP 는 `ScriptableRenderPass` 를 렌더러 기능이 넣는다(둘 다 패스 하나가 파일 하나, 기억에 의존한 비교).
 *          등록 · 조회를 하는 TU 는 `Core/Registry/RegistrationList.h` 를 include 한다(이 헤더는 목록 본문을 읽지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    class FramePassRecorder;
    class FramePSOManager;
    class FrameRecorder;
    struct FramePassContext;
    struct FrameRenderState;
    struct RenderGraphPassContext;

    /**
     * @class PassExecutorRegistration
     * @brief 실행 원형 하나의 등록 줄입니다. 파일 범위 정적 객체로 두면 등록부에 오르고 사라질 때 내린다(`OnlineProtocolEntry` 와 같은 꼴). 파일 머리말 참고.
     * @tparam TContext 원형이 받는 문맥입니다(`ViewPassExecuteContext` · `FramePassExecuteContext`). 등록부는 문맥마다 하나다(`TContext::getPassExecutorEntries`).
     */
    template <typename TContext>
    class PassExecutorRegistration final
    {
    public:
        /** @brief 등록 표의 형식입니다. 겹친 이름은 멈춘다 — 둘 중 하나를 버리면 그 이름을 적은 종류가 다른 원형으로 그려진다. */
        using EntryList = RegistrationList<const PassExecutorRegistration, DuplicateNamePolicy::Fatal>;
        /** @brief 원형의 기록 함수입니다. */
        using Function = void ( * )( const TContext& );

        static constexpr const utf8* kEntryKind = "Render pass executor";

        /** @param pName 원형 이름(문자열 리터럴)입니다 — 패스 종류 표의 `_executor` 칸과 같은 글이다(대소문자 무시). */
        PassExecutorRegistration( const utf8* pName, Function pRecord, source_location site = source_location::current() ) noexcept
            : _pName{ pName }
            , _pRecord{ pRecord }
            , _nameHash{ hashed_string::computeHash( RegistrationUtil::toName( pName ) ) }
            , _autoRegister{ this, &NamedEntryRegistry<PassExecutorRegistration>::subscribeEntry, site }
        {
        }
        PassExecutorRegistration( const PassExecutorRegistration& )            = delete;
        PassExecutorRegistration& operator=( const PassExecutorRegistration& ) = delete;

        const utf8*       getEntryName() const { return _pName; }
        bool              isEntryValid() const { return _pRecord != nullptr; }
        static EntryList& getEntries() { return TContext::getPassExecutorEntries(); }

        /** @brief 이름 @p name(대소문자 무시)의 원형 함수입니다. 등록되지 않은 이름이면 nullptr 입니다. 패스마다 부른다. */
        [[nodiscard]] static Function find( const hashed_string& name )
        {
            const NameHash nameHash = name.getHash();
            return findFunction( nameHash, name.view() );
        }
        /** @brief 코드가 아는 이름(미리 구한 해시)의 원형 함수입니다. */
        [[nodiscard]] static Function find( const HashedNameLiteral& name ) { return findFunction( name._hash, string_view{ name._pName } ); }

    private:
        /** @brief 해시가 같은 줄을 찾고 이름 글로 확인합니다 — 같은 해시의 다른 이름을 그 원형으로 돌리지 않는다. 글 비교는 해시가 맞은 줄에서 한 번이다. */
        static Function findFunction( NameHash nameHash, string_view name )
        {
            for ( const PassExecutorRegistration* pEntry : getEntries().getItems() )
            {
                if ( pEntry->_nameHash == nameHash && StringUtil::equals( RegistrationUtil::toName( pEntry->_pName ), name, TextCase::IgnoreCase ) )
                    return pEntry->_pRecord;
            }
            return nullptr;
        }

    private:
        const utf8*                                         _pName;
        Function                                            _pRecord;
        NameHash                                            _nameHash;
        StaticAutoRegister<const PassExecutorRegistration*> _autoRegister; ///< 칸을 다 채운 뒤 만들어 먼저 사라진다
    };

    struct ViewPassExecuteContext;
    struct FramePassExecuteContext;
    using ViewPassExecutorRegistration  = PassExecutorRegistration<ViewPassExecuteContext>;
    using FramePassExecutorRegistration = PassExecutorRegistration<FramePassExecuteContext>;

    /**
     * @struct ViewPassExecuteContext
     * @brief 뷰 패스 실행 원형이 받는 문맥입니다 — 패스 하나의 입력(패스 컨텍스트 · 서술 · 선언한 컬러 출력 · 깊이)과 원형이 쓰는 실행기의 기록 면입니다.
     * @details `FrameRecorder::executePass` 가 패스마다 하나 정한다. 기록 면은 지금 제 파일에 사는 원형이 쓰는 것만 낸다 — 새 원형이 실행기의 다른 일을 써야 하면 여기에 전달 함수를 더한다
     *          (몸통은 FrameRecorder.cpp, 실행기 멤버는 private 그대로). 렌더 패스를 닫는 것은 패스 컨텍스트다(`_context.endRenderPass()`).
     */
    struct ViewPassExecuteContext
    {
        FrameRecorder&                                         _recorder;
        FramePassContext&                                      _context;
        hashed_string                                          _passType;
        const RenderGraphPassDesc&                             _passDesc;            ///< 패스 서술
        const vector<RenderGraphPassDesc::ResolvedAttachment>& _declaredColor;       ///< 선언한 컬러 출력(선언 순서). DrawsDeclaredColor 패스는 비어 있지 않다
        hashed_string                                          _passDepth;           ///< 바인딩할 뎁스. 선언이 없거나 이번 프레임에 없으면 빈 이름
        bool                                                   _bTransparentBatch{}; ///< 이 패스가 투명 배치를 그리는지(테이블 플래그)

        /// @brief 원형 이름을 적지 않은 일반 풀스크린 종류(깃발 `GenericFullscreen`)가 받는 원형의 이름입니다. 그 원형의 등록과 실행기의 조회가 이 상수 하나를 본다.
        static constexpr HashedNameLiteral kGenericFullscreenExecutor{ "GenericFullscreen" };
        /** @brief 뷰 패스 원형의 등록 표입니다(등록 순서, 이름은 대소문자 무시). 함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다. */
        SW_API static ViewPassExecutorRegistration::EntryList& getPassExecutorEntries();

        /** @brief 이 패스의 PSO 입니다(`FramePSOManager::getPassPSO`). 없으면 무효 핸들입니다. */
        [[nodiscard]] RHIPipelineStateHandle getPassPSO() const;
        /** @brief 이 뷰에서 첫 컬러 출력이 원본에 이어졌으면(빠진 패스 — `TransientAttachmentPool::isForwarded`) true 입니다. 그런 패스는 기록하지 않는다. */
        [[nodiscard]] bool isOutputForwarded() const;
        /**
         * @brief 일반 풀스크린 원형의 그리기 앞 단계입니다(`FrameRecorder::prepareGenericFullscreenPass` — 빠진 패스 거르기 · 컴퓨트 구현 · 선언 입력 걸기 · 자동 노출).
         * @return 부른 쪽이 첫 컬러 출력에 그리면 true 입니다. false 면 이 패스의 일은 끝났다.
         */
        [[nodiscard]] bool prepareGenericFullscreen() const;
        /** @brief @p targetName 하나를 열어 풀스크린 삼각형을 그리고 닫습니다(`FrameRecorder::executeFullscreenInto`). */
        void drawFullscreenInto( RHIPipelineStateHandle pso, const hashed_string& targetName ) const;
        /** @brief 선언 입력을 걸고 첫 컬러 출력 위에(Load) 풀스크린 삼각형을 그립니다(`FrameRecorder::executeFullscreenOverOutput`). PSO 가 없으면 아무것도 하지 않습니다. */
        void drawFullscreenOverOutput( RHIPipelineStateHandle pso ) const;
        /** @brief 선언한 컬러 출력을 모두 선언 차례의 타깃으로 묶어 깊이와 함께 렌더 패스를 엽니다(`FrameRecorder::beginDeclaredColorPass`). 열지 못하면 false 입니다. */
        [[nodiscard]] bool beginDeclaredColorPass() const;
        /** @brief 열린 렌더 패스에 씬 메시를 그립니다(`FrameRecorder::drawSceneMeshes` — 투명 배치 여부는 이 패스의 것이다). */
        void drawSceneMeshes( RHIPipelineStateHandle pso ) const;
        /** @brief 첨부 @p source 를 @p destination 으로 통째로 복사합니다(`FrameRecorder::copyAttachment`). 둘 중 하나가 이번 프레임에 없으면 false 입니다. */
        [[nodiscard]] bool copyAttachment( const hashed_string& source, const hashed_string& destination ) const;
    };

    /**
     * @struct FramePassExecuteContext
     * @brief 프레임 패스 실행 원형이 받는 문맥입니다 — 프레임 데이터 · PSO · 그래프 문맥(이 패스의 리스트와 선언한 접근 핸들)입니다.
     * @details `FramePassRecorder::executePass` 가 패스마다 하나 정한다. 제 파일의 원형은 `_state` · `_psoManager` · `_graph` 만으로 기록하고, 실행기 파일에 남은 원형(멤버 함수)은 `_recorder` 로 불린다.
     */
    struct FramePassExecuteContext
    {
        FramePassRecorder&            _recorder;
        FrameRenderState&             _state;
        FramePSOManager&              _psoManager;
        const RenderGraphPassContext& _graph;

        /** @brief 프레임 패스 원형의 등록 표입니다(등록 순서, 이름은 대소문자 무시). */
        SW_API static FramePassExecutorRegistration::EntryList& getPassExecutorEntries();
    };
} // namespace sw
