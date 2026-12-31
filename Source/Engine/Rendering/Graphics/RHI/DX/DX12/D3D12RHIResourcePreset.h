/**
 * @file D3D12RHIResourcePreset.h
 * @brief 이름을 붙인 D3D12 리소스 프리셋입니다. "버퍼 하나를 어떻게 만드는가"를 한 곳에서 정합니다.
 *
 * [왜 프리셋인가]
 * D3D12 에서 버퍼를 만들려면 `D3D12_RESOURCE_DESC` 의 일곱 필드를 버퍼용 고정값으로 채워야
 * 합니다(`Dimension=BUFFER`, `Height=1`, `DepthOrArraySize=1`, `MipLevels=1`, `Format=UNKNOWN`,
 * `SampleDesc.Count=1`, `Layout=ROW_MAJOR`). 실제로 다른 것은 크기와 플래그뿐이고, 상수 버퍼, 구조 버퍼,
 * 업로드 스테이징, 리드백, 정점 버퍼, 전체 화면 정점 버퍼가 모두 이 프리셋을 씁니다.
 *
 * 이것은 샘플러 설정을 이름으로 만드는 것과 같은 생각입니다. 객체를 공유하는 것이 아니라 **값을 만드는
 * 방법에 이름을 붙입니다.** 힙 종류(업로드/기본/리드백)와 초기 상태는 부르는 쪽이 정합니다(`D3D12RHIDevice::createResource`). 그것이
 * 호출하는 곳마다 정말로 다른 결정이기 때문입니다.
 *
 * @note 크기를 `uint64` 로 받습니다. `elementSize * elementCount` 를 32비트로 곱해 `Width`(UINT64)에 넣으면
 *       넘칠 때 조용히 작은 버퍼가 됩니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include <d3d12.h>

namespace sw
{
    /**
     * @struct D3D12RHIResourcePreset
     * @brief 자주 쓰는 D3D12 리소스 설정을 이름으로 반환합니다.
     */
    struct D3D12RHIResourcePreset
    {
        /**
         * @brief 버퍼 리소스 디스크립터입니다.
         * @param sizeBytes 버퍼 크기(바이트).
         * @param flags     UAV 를 쓸 버퍼면 `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`.
         */
        static D3D12_RESOURCE_DESC makeBufferDesc( uint64 sizeBytes, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE )
        {
            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width            = sizeBytes;
            resourceDesc.Height           = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels        = 1;
            resourceDesc.Format           = DXGI_FORMAT_UNKNOWN;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            resourceDesc.Flags            = flags;
            return resourceDesc;
        }

        /** @brief 상태 전이 배리어입니다. @p subresource 의 기본값은 자원 전체(`ALL_SUBRESOURCES`)입니다. */
        static D3D12_RESOURCE_BARRIER makeTransitionBarrier( ID3D12Resource* pResource, D3D12_RESOURCE_STATES stateBefore, D3D12_RESOURCE_STATES stateAfter,
                                                             UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES )
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource   = pResource;
            barrier.Transition.StateBefore = stateBefore;
            barrier.Transition.StateAfter  = stateAfter;
            barrier.Transition.Subresource = subresource;
            return barrier;
        }

        /** @brief UAV 배리어입니다. 앞선 UAV 접근이 끝난 뒤에 다음 UAV 접근이 시작한다. */
        static D3D12_RESOURCE_BARRIER makeUAVBarrier( ID3D12Resource* pResource )
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type          = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = pResource;
            return barrier;
        }

        /** @brief 서브리소스 번호로 가리키는 복사 위치입니다. */
        static D3D12_TEXTURE_COPY_LOCATION makeSubresourceLocation( ID3D12Resource* pResource, UINT subresourceIndex )
        {
            D3D12_TEXTURE_COPY_LOCATION location{};
            location.pResource        = pResource;
            location.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            location.SubresourceIndex = subresourceIndex;
            return location;
        }

        /** @brief 버퍼 안의 배치 풋프린트로 가리키는 복사 위치입니다. */
        static D3D12_TEXTURE_COPY_LOCATION makeFootprintLocation( ID3D12Resource* pBuffer, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint )
        {
            D3D12_TEXTURE_COPY_LOCATION location{};
            location.pResource       = pBuffer;
            location.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            location.PlacedFootprint = footprint;
            return location;
        }
    };
} // namespace sw
