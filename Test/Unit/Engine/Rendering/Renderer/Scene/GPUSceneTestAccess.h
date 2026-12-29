/**
 * @file GPUSceneTestAccess.h
 * @brief 테스트가 `GPUScene` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GPUSceneTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GPUSceneTestAccess @brief `GPUScene` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUSceneTestAccess
    {
        static constexpr const utf8* kCollectCPUFilteredSlotLists = "collectCPUFilteredSlotLists";
        static constexpr const utf8* kCollectCompactSegments = "collectCompactSegments";

        static void collectCPUFilteredSlotLists( const vector<GPUInstance>& listInstance, const vector<uint32>* pListOrder, uint32 orderCount, vector_reference<const GPUMeshBatch> listBatch, vector_reference<const GPUCullSlotVisibility> listSlot, CPUFilteredSlotLists& outLists ) { test::ReflectedMethod<void( const vector<GPUInstance>&, const vector<uint32>*, uint32, vector_reference<const GPUMeshBatch>, vector_reference<const GPUCullSlotVisibility>, CPUFilteredSlotLists& )>::callStatic<GPUScene>( kCollectCPUFilteredSlotLists, listInstance, pListOrder, orderCount, listBatch, listSlot, outLists ); }
        static void collectCompactSegments( vector_reference<const GPUMeshBatch> listBatch, vector_reference<const GPUMeshBatchBinding> listBinding, uint32 opaqueCount, vector<uint32>& outListSegmentCount ) { test::ReflectedMethod<void( vector_reference<const GPUMeshBatch>, vector_reference<const GPUMeshBatchBinding>, uint32, vector<uint32>& )>::callStatic<GPUScene>( kCollectCompactSegments, listBatch, listBinding, opaqueCount, outListSegmentCount ); }
    };
} // namespace sw
