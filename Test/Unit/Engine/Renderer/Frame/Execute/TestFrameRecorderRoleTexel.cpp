#include "pch.h"

#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Frame/Execute/FrameRecorder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameRecorderRoleTexel )

// 역할 칸에 첨부를 걸 때 따라 채우는 텍셀 값(g_SourceTexel). 값은 첨부 이름이 아니라 걸린 역할을 따른다.

using namespace sw;

/**
 * @brief [FrameRecorderRoleTexelTest] 원본 역할에 건 첨부는 (1/w, 1/h, w, h) 를 받고, 다른 역할 칸 · 크기를 모르는 첨부는 받지 않는다.
 * @details `_listInputRole` 로 원본에 건 BloomBright 는 원본 역할 이름으로 걸리므로 첫 단언과 같은 값을 받는다.
 *          변이: BloomBright 칸에도 값을 내면 둘째 단언이, 크기 0 을 거르지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( FrameRecorderRoleTexelTest, OnlySourceRoleGetsTexel )
{
    const AttachmentNames& names  = attachmentNames();
    const optional<float4> source = FrameRecorder::computeRoleTexel( names.getEngineTexture( EngineTextureRole::SourceColor ), 640, 360 );
    SW_REQUIRE_TRUE( source.has_value() );
    SW_EXPECT_NEAR( 1.0f / 640.0f, source->_x, 1.0e-9f );
    SW_EXPECT_NEAR( 1.0f / 360.0f, source->_y, 1.0e-9f );
    SW_EXPECT_NEAR( 640.0f, source->_z, 0.0f );
    SW_EXPECT_NEAR( 360.0f, source->_w, 0.0f );
    SW_EXPECT_FALSE( FrameRecorder::computeRoleTexel( names.getEngineTexture( EngineTextureRole::BloomBright ), 640, 360 ).has_value() );
    SW_EXPECT_FALSE( FrameRecorder::computeRoleTexel( names.getEngineTexture( EngineTextureRole::SourceColor ), 0, 360 ).has_value() );
}

SW_TEST_FILE_END()
