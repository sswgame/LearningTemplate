// MultiplayerConditionsViewModelTest — Conditions 탭의 프로세스별 패널 값(nogpu, 세션 없이 칸만 본다).
#include "pch.h"

#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerConditionsViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMultiplayerConditionsViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 안을 보는 테스트 창구입니다(반사 개발 칸 · 개발 메서드, friend 없음). 세션이 세우는 프로세스 칸을 직접 세운다. */
    struct MultiplayerConditionsViewModelTestAccess
    {
        using ProcessLink = MultiplayerConditionsViewModel::ProcessLink;

        static void resizeLinks( MultiplayerConditionsViewModel& model, size_t processCount ) { test::ReflectedFieldRead::edit<vector<ProcessLink>>( model, "_listLink" ).resize( processCount ); }
        static void setAllLinks( MultiplayerConditionsViewModel& model, NetEmulationDirection direction, const MultiplayerConditionsViewModel::EmulationParams& params )
        {
            test::ReflectedMethod<void( NetEmulationDirection, const MultiplayerConditionsViewModel::EmulationParams& )>::call( model, "setAllLinks", direction, params );
        }
        static const MultiplayerConditionsViewModel::EmulationParams& getSendLink( MultiplayerConditionsViewModel& model, int32 processIndex ) { return findLink( model, processIndex )->_up; }
        static const MultiplayerConditionsViewModel::EmulationParams& getReceiveLink( MultiplayerConditionsViewModel& model, int32 processIndex ) { return findLink( model, processIndex )->_down; }

    private:
        static ProcessLink* findLink( MultiplayerConditionsViewModel& model, int32 processIndex ) { return test::ReflectedMethod<ProcessLink*( int32 )>::call( model, "findLink", processIndex ); }
    };
} // namespace

/** @brief [MultiplayerConditionsViewModelTest] 모두에 보낸 한 방향 값은 모든 프로세스의 그 방향 패널 값이 된다 — 대상 칸만 바꾸면 다른 프로세스를 고를 때 보낸 적 없는 옛 값이 보였다 */
SW_TEST_CASE( MultiplayerConditionsViewModelTest, ApplyToAllStoresTheValueForEveryProcess )
{
    using Access = MultiplayerConditionsViewModelTestAccess;
    MultiplayerConditionsViewModel model;
    Access::resizeLinks( model, 3 );
    MultiplayerConditionsViewModel::EmulationParams up{};
    up._latencyMilliseconds = 120.0f;
    MultiplayerConditionsViewModel::EmulationParams down{};
    down._lossPercent = 5.0f;
    model.setLink( 0, up, down );

    Access::setAllLinks( model, NetEmulationDirection::Up, up );
    for ( int32 processIndex = 0; processIndex < 3; ++processIndex )
    {
        SW_EXPECT_NEAR( 120.0f, Access::getSendLink( model, processIndex )._latencyMilliseconds, 1e-4f );
    }
    SW_EXPECT_NEAR( 0.0f, Access::getReceiveLink( model, 1 )._lossPercent, 1e-4f ); // 보내지 않은 방향은 그대로다
    SW_EXPECT_NEAR( 5.0f, Access::getReceiveLink( model, 0 )._lossPercent, 1e-4f );
}

SW_TEST_FILE_END()
