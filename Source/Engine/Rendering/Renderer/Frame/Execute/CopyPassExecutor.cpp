/**
 * @file CopyPassExecutor.cpp
 * @brief 복사 실행 원형입니다(장면 색 사본 · 멀티샘플 리졸브) — 원본 색(SourceColor 역할 입력)을 선언한 컬러 출력으로 그대로 복사한다. 셰이더도 PSO 도 없다.
 * @details 반투명 패스는 장면 색에 섞으며 쓰므로 그 색을 읽을 수 없다(물의 굴절). 둘은 같은 크기 · 형식이어야 한다(파이프라인이 같은 형식으로 선언한다).
 *          계약(`RenderPassKindInfo`)이 SourceColor 를 필수로 검사했다. 원본이 멀티샘플이면 `blitTexture` 가 샘플을 평균 내 푼다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"

namespace sw
{
    namespace
    {
        void recordCopyPass( const ViewPassExecuteContext& pass )
        {
            // 읽는 패스가 이번 뷰에 모두 비활성이면 뷰 패스 고르기가 출력을 빼고 이 패스를 비활성으로 적는다(`CullWhenUnconsumed`) — 실행 입구가 거르지만 출력이 없는 경우도 지킨다
            // (풀 해상도 HDR 복사 한 번이 매 프레임 0.27 ms 였다).
            if ( pass.isOutputForwarded() )
                return;
            const RenderGraphPassDesc::ResolvedAttachment* pSourceInput = pass._passDesc.findInputByRole( EngineTextureRole::SourceColor );
            SW_ASSERT( pSourceInput != nullptr );
            if ( pSourceInput != nullptr )
                (void)pass.copyAttachment( pSourceInput->_attachment, pass._declaredColor[0]._attachment ); // 이번 프레임에 없는 첨부면 복사할 것이 없다
        }

        const ViewPassExecutorRegistration s_copyExecutor{ "Copy", &recordCopyPass };
    } // namespace
} // namespace sw
