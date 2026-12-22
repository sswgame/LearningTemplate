/**
 * @file TestRHIIndirectDrawPath.cpp
 * @brief 간접 드로우가 고르는 길(`RHIIndirectDrawPathInfo::select`). DX12 · Vulkan · GL 이 같이 쓴다.
 * @details GPU 없이 본다. 실제 그리기는 백엔드 시나리오가 본다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIIndirectDrawPath.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIIndirectDrawPath )

using namespace sw;

/**
 * @brief [RHIIndirectDrawPathTest] 개수 버퍼를 줬고 장치가 하는데 버퍼가 부서졌으면 드로우를 버린다. 장치가 못 하면 상한만큼 그리는 계약 그대로다
 * @details 변이: 부서진 개수 버퍼를 멀티 드로우로 떨어뜨리면(옛 Vulkan 모양, GL · DX12 는 개수 버퍼 없이 상한만큼 그렸다) 첫 단언이 진다.
 */
SW_TEST_CASE( RHIIndirectDrawPathTest, BrokenCountBufferDropsTheIndirectDraw )
{
    using Path = RHIIndirectDrawPath;
    SW_EXPECT_TRUE( RHIIndirectDrawPathInfo::select( true, true, false, true ) == Path::Drop );
    SW_EXPECT_TRUE( RHIIndirectDrawPathInfo::select( true, true, true, true ) == Path::CountBuffer );
    SW_EXPECT_TRUE( RHIIndirectDrawPathInfo::select( true, false, false, true ) == Path::MultiDraw );
    SW_EXPECT_TRUE( RHIIndirectDrawPathInfo::select( false, true, false, false ) == Path::EachCommand );
}

SW_TEST_FILE_END()
