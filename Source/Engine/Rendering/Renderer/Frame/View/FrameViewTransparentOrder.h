/**
 * @file FrameViewTransparentOrder.h
 * @brief 추가 뷰 하나의 투명 그리기 차례입니다 — 배치 순서 · 입자 자리와, 배치 안을 뷰 순서로 되돌리는 순번 테이블(GPU 정렬) · 슬롯 스트림(CPU).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @struct FrameViewTransparentOrder
     * @brief 뷰의 투명 차례입니다. 비어 있으면(`clear`) 주 시점의 차례로 그린다. 채우는 일은 `FrameViewResources::applyViewTransparentOrder` 가 한다.
     */
    struct FrameViewTransparentOrder
    {
        uint32              _tailBase{ 0 };  ///< 순번 테이블 0번의 인스턴스 번호
        RHIStructuredBuffer _rank;           ///< 이 뷰의 투명 순번 테이블(정렬 디스패치 t2). GPU 정렬 백엔드에서 쓴다.
        vector<uint32>      _listBatchOrder; ///< 이번 프레임 이 뷰의 투명 배치 순서(비면 주 순서를 쓴다)
        /// @brief 이번 프레임 이 뷰의 입자 그리기 순서와 자리(`_listBatchOrder` 안의 자리)입니다. `_bHasParticleOrder` 가 0 이면 주 시점의 것을 쓴다.
        vector<GPUTransparentParticleSlot> _listParticleSlot;
        vector<uint32>                     _listInstanceSlot;                    ///< 지금 `_instanceSlotStream` 에 들어 있는 내용(같으면 다시 만들지 않는다)
        RHIGeometryBuffer                  _instanceSlotStream;                  ///< 이 뷰의 인스턴스 슬롯 스트림(꼬리만 뷰 순서). 컬링이 없는 백엔드(DX11)에서 쓴다.
        uint8                              _bHasParticleOrder{ SW_FALSE };       ///< `_listParticleSlot` 이 이 뷰의 배치 순서와 짝인지
        uint8                              _bHasRank{ SW_FALSE };                ///< 이번 프레임에 `_rank` 로 정렬한다.
        uint8                              _bUsesInstanceSlotStream{ SW_FALSE }; ///< 이번 프레임에 `_instanceSlotStream` 으로 그린다.

        /** @brief 이번 프레임의 차례(배치 순서 · 입자 자리 · 깃발)를 비웁니다. 버퍼는 놓지 않습니다. */
        void clear();
        /** @brief 순번 테이블 · 슬롯 스트림을 놓고 차례를 비웁니다. 디바이스가 없으면 핸들만 잊습니다. */
        void release( IRHIDevice* pDevice );
    };
} // namespace sw
