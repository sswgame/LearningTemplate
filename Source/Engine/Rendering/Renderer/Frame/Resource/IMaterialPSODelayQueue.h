/**
 * @file IMaterialPSODelayQueue.h
 * @brief 머티리얼 변형 PSO 요청을 빌더 줄에 넣기 전에 붙잡아 두는 개발 확장점입니다(`-gv_psoVariantDelayFrames`).
 * @details 결정적 실행은 변형을 그 프레임에 다 만들어 `Pending` 이 보이지 않는다. 개발 도구가 요청을 몇 프레임 붙잡으면 그동안 기본 변형으로 대신 그리는 길을 시나리오가 볼 수 있다.
 *          붙잡은 요청의 표는 개발 도구(`Dev/Tools/Client/Render`)가 들고, 구현은 정적 등록자(`AutoRegister`)로 만들기 함수를 건다. 배포 구성 · 전용 서버는 그 소스를 짓지 않아
 *          `create` 가 nullptr 이고 `MaterialPSOVariantManager` 는 아무것도 부르지 않는다(`IRenderFrameValidator` 와 같은 꼴). 관리자 하나가 하나를 만들어 든다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/StaticAutoRegister.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"

namespace sw
{
    class Subscription;

    /**
     * @class IMaterialPSODelayQueue
     * @brief 렌더 스레드에서 `MaterialPSOVariantManager` 가 부르는 요청 붙잡기 창구입니다.
     */
    class SW_API IMaterialPSODelayQueue
    {
    public:
        /** @brief 붙잡힌 변형 생성 요청입니다. `_releaseFrame` 이 지나면 관리자가 빌더 줄에 넣는다. */
        struct HeldRequest
        {
            MaterialPSOKey       _key{};
            RHIPipelineStateDesc _desc{};
            uint64               _releaseFrame{ 0 };
            Priority             _priority{ Priority::Low };
        };

        virtual ~IMaterialPSODelayQueue() = default;

        /**
         * @brief 기본 변형이 아닌 변형의 요청을 붙잡으면 true 입니다(@p inoutDesc 를 가져간다). 붙잡지 않으면 false 이고 @p inoutDesc 는 그대로입니다.
         * @details 같은 키의 앞 요청이 있으면 버린다(핫 리로드가 지운 뒤 다시 올린 키를 두 번 만들지 않게). 풀 때는 @p frameNumber 에 지연 프레임 수를 더해 정한다.
         */
        [[nodiscard]] virtual bool tryHold( const MaterialPSOKey& key, RHIPipelineStateDesc& inoutDesc, Priority priority, uint64 frameNumber ) = 0;
        /** @brief @p key 의 붙잡힌 요청이 있으면 @p outRequest 로 꺼내고 true 입니다(같은 키를 기본 변형으로 물을 때 지금 바로 내보낸다). */
        [[nodiscard]] virtual bool tryTake( const MaterialPSOKey& key, HeldRequest& outRequest ) = 0;
        /** @brief 풀 때가 된(`_releaseFrame` <= @p frameNumber) 요청을 모두 @p outListRequest 뒤에 꺼냅니다. */
        virtual void takeDue( uint64 frameNumber, vector<HeldRequest>& outListRequest ) = 0;

        /** @brief 만드는 함수입니다(등록 칸에 거는 값). */
        using Factory = unique_ptr<IMaterialPSODelayQueue> ( * )();
        /** @brief 걸린 만들기 함수로 하나 만듭니다. 걸린 것이 없으면(배포 · 전용 서버) nullptr 입니다. */
        [[nodiscard]] static unique_ptr<IMaterialPSODelayQueue> create();

        /** @brief 개발 도구가 정적 객체로 만들기 함수를 겁니다 — 공통 틀 `StaticAutoRegister` 라 건 이미지가 내려가면 뗀다. */
        using AutoRegister = SubscribeAutoRegister<IMaterialPSODelayQueue, Factory>;

    private:
        friend AutoRegister;

        /** @brief 만들기 함수를 걸고 그 걸기를 소유하는 구독을 돌려줍니다. 이미 다른 것이 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( Factory factory );
    };
} // namespace sw
