// 소스 경로 판정(`SourcePathUtil`)의 사례 — 상수식이라 컴파일이 검사한다. 사례는 `Config/Build/DevFolders.json` 의 지금 표를 따른다.
#include "pch.h"

#include "Core/Base/SourcePathUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSourcePathUtil )

using namespace sw;

// 빌드가 주는 경로 꼴은 저장소 루트 기준 상대 경로다(Windows 는 `\`). 절대 경로 사례는 뿌리를 어디서 찾는지 보는 것이다.
static_assert( SourcePathUtil::isDevelopmentSourcePath( "Source\\Editor\\SelfTest\\EditorWatchUtil.h" ) );
static_assert( SourcePathUtil::isDevFolderSourcePath( "Source/Dev/Tools/DebugDraw/VisualLoggerSubsystem.cpp" ) );
static_assert( SourcePathUtil::isTestSourcePath( "Test\\Unit\\Engine\\Audio\\TestMixer.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "Source/Engine/Audio/AudioEngine.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Dev/Tools/Network/NetEmulationSubsystem.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:\\Repo\\Source\\Editor\\SelfTest\\EditorWatchUtil.h" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "/home/u/Repo/Source/Game/Samples/Hub/Dev/HubDevCommands.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Dev/Game/GameSettingsLaunchOverride.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Dev/Features/ClassicJRPG/JRPGDevTools.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Game/Framework/Kits/Genre/RPG/ClassicJRPG/Dev/X.cpp" ) == false ); // 키트의 개발 몫은 개발 기능 DLL(`Dev/Features/<키트>/`)
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/X.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Dev/Engine/Network/HTTP/FileserveClient.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Game/Framework/Runtime/Developer/X.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Dev/Repo/Source/Engine/Audio/AudioEngine.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Game/Samples/Hub/DevilComponent.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Engine/Animation/Dev/X.cpp" ) == false ); // 표 밖 Dev/ — CMake 도 configure 를 멈춘다
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Game/Framework/Runtime/Editor/X.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Engine/Tests.cpp" ) == false );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Source/Engine/System/Config/Tests/X.cpp" ) == false ); // 테스트 자리는 `Test/` 뿌리뿐이다
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:/Repo/Test/Unit/Engine/System/Config/TestGlobalVariableMacro.cpp" ) );
static_assert( SourcePathUtil::isDevelopmentSourcePath( "D:\\Repo\\Test\\Framework\\TestRunner.cpp" ) );
// 소스 뿌리(`Source/` · `Test/<아래 폴더>/`)가 경로에 없으면 폴백 없이 거짓이다 — 뿌리 없는 `Dev/` · `Unit/` 를 개발 · 테스트 소스로 읽지 않는다.
static_assert( SourcePathUtil::isDevelopmentSourcePath( "Dev/Tools/Network/NetEmulationSubsystem.cpp" ) == false );
static_assert( SourcePathUtil::isDevFolderSourcePath( "Dev/Tools/DebugDraw/VisualLoggerSubsystem.cpp" ) == false );
static_assert( SourcePathUtil::isTestSourcePath( "Unit/Engine/Audio/TestMixer.cpp" ) == false );
static_assert( SourcePathUtil::isTestSourcePath( "D:\\Repo\\Test\\Integration\\Fuzz\\FuzzEngineScope.cpp" ) );

static_assert( SourcePathUtil::isDevFolderSourcePath( "D:/Repo/Source/Dev/Tools/DebugDraw/VisualLoggerSubsystem.cpp" ) );
static_assert( SourcePathUtil::isDevFolderSourcePath( "D:\\Repo\\Source\\Dev\\Engine\\System\\Console\\X.cpp" ) );
static_assert( SourcePathUtil::isDevFolderSourcePath( "/home/u/Repo/Source/Game/Samples/Hub/Dev/HubDevCommands.cpp" ) );
static_assert( SourcePathUtil::isDevFolderSourcePath( "D:/Repo/Source/Editor/Panels/Config/GlobalVariables/X.cpp" ) == false ); // 에디터 설정은 일반 변수다(전역 변수 창에 나온다)
static_assert( SourcePathUtil::isDevFolderSourcePath( "D:/Repo/Test/Unit/Dev/Tools/X.cpp" ) == false );                         // 테스트는 일반 매크로 자체를 시험한다
static_assert( SourcePathUtil::isDevFolderSourcePath( "D:/Dev/Repo/Source/Engine/Audio/AudioEngine.cpp" ) == false );
static_assert( SourcePathUtil::isDevFolderSourcePath( "D:/Repo/Source/Game/Samples/Hub/DevilComponent.cpp" ) == false );

static_assert( SourcePathUtil::isTestSourcePath( "D:/Repo/Test/Unit/Engine/Audio/TestMixer.cpp" ) );
static_assert( SourcePathUtil::isTestSourcePath( "/home/u/Repo/Test/Integration/Fuzz/FuzzEngineScope.cpp" ) );
static_assert( SourcePathUtil::isTestSourcePath( "D:/Test/Unit/Repo/Source/Engine/Audio/Mixer.cpp" ) == false ); // 체크아웃 경로의 같은 이름은 세지 않는다
static_assert( SourcePathUtil::isTestSourcePath( "D:/Repo/Source/Engine/Test/Mixer.cpp" ) == false );            // 소스 안의 `Test` 폴더는 뿌리가 아니다
static_assert( SourcePathUtil::isTestSourcePath( "D:/Repo/Source/Dev/Tools/Network/NetEmulationSubsystem.cpp" ) == false );
static_assert( SourcePathUtil::matchPrefix( SourcePathUtil::findModuleRelativePath( "D:/Repo/Test/Unit/Editor/Panels/TestX.cpp" ), "Editor/Panels/" ) != nullptr );
static_assert( SourcePathUtil::findModuleRelativePath( "D:/Repo/Test/Framework/TestRunner.cpp" ) == nullptr );
static_assert( SourcePathUtil::isTestSourcePath( "D:/Repo/Test/Mods/demo/Demo.cpp" ) );     // 테스트 뿌리 아래 폴더 전부
static_assert( SourcePathUtil::isTestSourcePath( "D:/Repo/Test/Unitary/X.cpp" ) == false ); // 아래 폴더 이름은 통째로 맞춘다

SW_TEST_FILE_END()
