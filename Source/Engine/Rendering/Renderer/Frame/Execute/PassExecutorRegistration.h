/**
 * @file PassExecutorRegistration.h
 * @brief 실행 원형의 등록 줄(원형 이름 → 기록 함수)과 원형이 받는 문맥 둘(뷰 패스 · 프레임 패스)입니다.
 * @details 패스 종류 표(`RenderPassTypeInfo`)는 파이프라인 층의 데이터라 실행기를 모른다. 그래서 종류의 줄은 원형 이름만 적고(`RenderPassTypeInfo::getExecutorName`),
 *          이름과 함수의 짝은 원형의 .cpp 가 정적 객체 하나로 올린다. 실행기의 기록 면(private)을 쓰는 원형은 몸통을 `PassExecutorBody` 의 특수화에 둔다:
 * @code
 *     namespace { struct SepiaPassExecutor; } // 이 파일의 열쇠 형식
 *     template <> struct PassExecutorBody<SepiaPassExecutor>
 *     {
 *         static void executeSepiaPass( const ViewPassExecuteContext& input ) { FrameGraphExecutor& executor = input._executor; ... }
 *         static inline const ViewPassExecutorRegistration s_sepiaExecutor{ "Sepia", &PassExecutorBody<SepiaPassExecutor>::executeSepiaPass };
 *     };
 * @endcode
 *          등록 줄을 특수화의 정적 멤버로 두면 익명 네임스페이스가 열쇠 형식 하나로 끝나고, 열쇠가 파일 안에 남아 원형 파일을 복사해도 특수화가 겹치지 않는다.
 *          새 원형은 새 .cpp 하나이고 실행기(`FrameGraphExecutor` · `FramePassExecutor`)의 헤더 · 표를 고치지 않는다. 실행기에 원형의 선언도 표도 없다.
 *          프레임 데이터와 PSO 만으로 기록하는 원형은 특수화 없이 평범한 함수를 올린다(VFXPassExecutor.cpp). 겹친 이름(대소문자 무시)은 등록 때 멈춘다(뒤 원형을 조용히 가리지 않는다).
 *          조회는 종류의 줄이 적은 이름의 해시를 원형 수만큼 견주고, 해시가 맞은 줄에서 글을 한 번 확인한다. 등록부는 정적 초기화에서만 바뀌고 기록 스레드는 읽기만 한다.
 *          줄이 적은 이름이 등록부에 없으면 `find` 가 nullptr 를 돌려주고 실행기가 오류로 멈춘다. 단위 테스트(`PassTypeExecutorTest`)가 배포 표의 모든 종류를 GPU 없이 본다.
 *          언리얼은 패스를 `GraphBuilder.AddPass` 람다로, 유니티 SRP 는 `ScriptableRenderPass` 를 렌더러 기능이 넣는다(둘 다 패스 하나가 파일 하나, 기억에 의존한 비교).
 *          언리얼의 패스 몸통은 렌더러(`FSceneRenderer`)의 멤버 함수가 파일마다 나뉘어 있어 패스를 더할 때 렌더러 헤더를 고친다 — 여기서는 몸통이 실행기의 벗이라 헤더를 고치지 않는다.
 *          등록 · 조회를 하는 TU 는 `Core/Registry/RegistrationList.h` 를 include 한다(이 헤더는 목록 본문을 읽지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    class FramePassExecutor;
    class FramePSOManager;
    class FrameGraphExecutor;
    struct FramePassContext;
    struct FrameRenderState;
    struct RenderGraphPassContext;

    /**
     * @class PassExecutorRegistration
     * @brief 실행 원형 하나의 등록 줄입니다. 정적 객체(특수화의 정적 멤버 · 파일 범위)로 두면 등록부에 오르고 사라질 때 내린다(`OnlineProtocolEntry` 와 같은 꼴). 파일 머리말 참고.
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

        static constexpr const utf8* kEntryType = "Render pass executor";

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

    /**
     * @struct PassExecutorBody
     * @brief 실행기의 기록 면을 쓰는 실행 원형의 몸통 자리입니다. 원형의 .cpp 가 제 열쇠 형식(무명 이름공간의 선언뿐인 구조체)으로 특수화해 기록 함수를 정적 멤버로 둔다.
     * @details 실행기(`FrameGraphExecutor` · `FramePassExecutor`)가 이 템플릿의 특수화를 벗으로 둔다 — 원형임을 형식으로 밝힌 코드만 실행기의 private 기록 면 · 상태를 쓰고,
     *          원형을 더해도 실행기 헤더에 선언이나 전달 함수를 더하지 않는다. 본 템플릿은 정의하지 않는다(특수화하지 않고 쓰면 컴파일 오류다).
     * @tparam TPass 원형 파일의 열쇠 형식입니다(파일 이름과 같은 이름).
     */
    template <typename TPass>
    struct PassExecutorBody;

    struct ViewPassExecuteContext;
    struct FramePassExecuteContext;
    using ViewPassExecutorRegistration  = PassExecutorRegistration<ViewPassExecuteContext>;
    using FramePassExecutorRegistration = PassExecutorRegistration<FramePassExecuteContext>;

    /**
     * @struct ViewPassExecuteContext
     * @brief 뷰 패스 실행 원형이 받는 문맥입니다 — 패스 하나의 입력(패스 컨텍스트 · 서술 · 선언한 컬러 출력 · 깊이)과 실행기입니다.
     * @details `FrameGraphExecutor::executePass` 가 패스마다 하나 정한다. 실행기의 기록 면(렌더 패스 열기 · 그리기 · 입력 걸기)은 `_executor` 로 바로 부른다 — 원형의 몸통이
     *          실행기의 벗이다(`PassExecutorBody`). 렌더 패스를 닫는 것은 패스 컨텍스트다(`_context.endRenderPass()`).
     */
    struct ViewPassExecuteContext
    {
        FrameGraphExecutor&                                    _executor;
        FramePassContext&                                      _context;
        hashed_string                                          _passType;
        const RenderGraphPassDesc&                             _passDesc;            ///< 패스 서술
        const vector<RenderGraphPassDesc::ResolvedAttachment>& _listDeclaredColor;   ///< 선언한 컬러 출력(선언 순서). DrawsDeclaredColor 패스는 비어 있지 않다
        hashed_string                                          _passDepth;           ///< 바인딩할 뎁스. 선언이 없거나 이번 프레임에 없으면 빈 이름
        bool                                                   _bTransparentBatch{}; ///< 이 패스가 투명 배치를 그리는지(테이블 플래그)

        /// @brief 원형 이름을 적지 않은 일반 풀스크린 종류(깃발 `GenericFullscreen`)가 받는 원형의 이름입니다. 그 원형의 등록과 실행기의 조회가 이 상수 하나를 본다.
        static constexpr HashedNameLiteral kGenericFullscreenExecutor{ "GenericFullscreen" };
        /** @brief 뷰 패스 원형의 등록 표입니다(등록 순서, 이름은 대소문자 무시). 함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다. */
        SW_API static ViewPassExecutorRegistration::EntryList& getPassExecutorEntries();
    };

    /**
     * @struct FramePassExecuteContext
     * @brief 프레임 패스 실행 원형이 받는 문맥입니다 — 프레임 데이터 · PSO · 그래프 문맥(이 패스의 리스트와 선언한 접근 핸들)입니다.
     * @details `FramePassExecutor::executePass` 가 패스마다 하나 정한다. 프레임 데이터와 PSO 만 쓰는 원형은 `_state` · `_psoManager` · `_graph` 로 기록하고,
     *          실행기의 상태(컬링 일감 · 가림 판정 · 자리표)를 쓰는 원형은 몸통을 `PassExecutorBody` 의 특수화에 두고 `_executor` 로 부른다.
     */
    struct FramePassExecuteContext
    {
        FramePassExecutor&            _executor;
        FrameRenderState&             _state;
        FramePSOManager&              _psoManager;
        const RenderGraphPassContext& _graph;

        /** @brief 프레임 패스 원형의 등록 표입니다(등록 순서, 이름은 대소문자 무시). */
        SW_API static FramePassExecutorRegistration::EntryList& getPassExecutorEntries();
    };
} // namespace sw
