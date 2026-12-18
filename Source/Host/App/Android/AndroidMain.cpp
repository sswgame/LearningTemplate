/**
 * @file AndroidMain.cpp
 * @brief Android NativeActivity 의 진입점입니다(`android_native_app_glue` 가 자기 스레드에서 `android_main` 을 부른다). 앱 수명은 데스크톱과 같은 `AppEntry::run` 이다.
 * @details 명령줄은 인텐트의 문자열 추가값(`AndroidWindow::kIntentArgumentsExtra`)이다 — 데스크톱과 같은 글을 따옴표 규칙으로 나눈다(`-scenario` · `-log` …).
 *          표면이 생긴 뒤에 앱을 세운다(RHI 가 창을 찾는다).
 *          개발 구성에서 `-fileserve=<주소>` 면 팩을 APK 대신 PC 의 Fileserve 서버에서 받아 읽는다(엔진이 첫 팩을 읽기 전에 건다).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/FileServe/FileServeContentSource.h"
#include "Engine/Window/Android/AndroidWindow.h"

#include "Host/App/AppEntry.h"

#include "Foundation/File/Android/AndroidAssetFileReader.h"
#include "Foundation/File/BundledContentFileSource.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <android_native_app_glue.h>

// NOLINTNEXTLINE(readability-identifier-naming): NDK 글루가 부르는 이름이다
namespace
{
    constexpr int32 kWaitForever = -1; ///< ALooper_pollOnce 의 시한 없음
} // namespace

extern "C" void android_main( android_app* pApp )
{
    sw::AndroidWindow::setApplication( pApp );
    // 내부 저장소 경로는 아래 환경 변수 두 곳과 Fileserve 거울이 모두 쓴다. 처음 쓰기 전에 본다.
    if ( pApp->activity->internalDataPath == nullptr )
        sw::reportFatalError( "AndroidMain: the activity has no internal data path - the process roots cannot be set" );
    // 세이브 · 설정 자리 — 앱 샌드박스의 내부 저장소(유니티 persistentDataPath 와 같은 자리). 사용자 폴더 규칙이 없는 플랫폼이라 부팅이 정한다(UserDataPath).
    // 로거가 서기 전이라 실패는 치명 보고로 멈춘다. 이 값이 없으면 세이브 자리를 정할 수 없다.
    if ( sw::Process::trySetEnvironment( sw::kUserDataRootVariable, pApp->activity->internalDataPath ) == false )
        sw::reportFatalError( "AndroidMain: 사용자 데이터 루트 변수를 정하지 못했다 - 세이브 자리를 정할 수 없다" );
    if ( sw::AndroidWindow::waitForInitialSurface() == false )
        return; // 표면이 생기기 전에 액티비티가 닫혔다
    // argv 는 C 와 같은 모양이다 — 첫 칸이 프로그램 이름이고 끝은 nullptr 이다. 글은 이 함수가 끝날 때까지 산다(AppEntry::run 이 그 안에서 돈다).
    sw::vector<sw::string> listArgument = sw::StringUtil::splitQuotedTokens( sw::AndroidWindow::readIntentArguments() );
    listArgument.insert( listArgument.begin(), sw::string( "SWApp" ) );
    sw::vector<utf8*> listArgumentPointer;
    for ( sw::string& argument : listArgument )
    {
        listArgumentPointer.push_back( argument.data() );
    }
    listArgumentPointer.push_back( nullptr );

    // 루트와 콘텐츠 소스는 무엇이 읽기 전에 건다 — 앱 전용 폴더가 바이너리 폴더를 대신하고(ProcessRoots), 팩 폴더 경로는 APK 의 assets/Packs 로 옮겨 읽는다.
    if ( sw::Process::trySetEnvironment( sw::kAndroidAppFolderVariable, pApp->activity->internalDataPath ) == false )
        sw::reportFatalError( "AndroidMain: setting the app folder variable failed - the process roots cannot be set" );
    const sw::AndroidAssetFileReader   assetReader{ pApp->activity->assetManager };
    const sw::BundledContentFileSource packSource{ assetReader, sw::ProcessRoots::get()._packs, sw::constant::path::kPacksFolder };
    const sw::IContentFileSource*      pPackSource = &packSource;
    // 개발 구성은 `-fileserve=<주소>` 면 팩을 PC 서버에서 받는다. 창구는 EngineDev 의 정적 등록이라 배포는 nullptr 이다. 소스는 `AppEntry::run` 동안 산다.
    const sw::IFileServeMount*                   pFileServeMount = sw::IFileServeMount::find();
    const sw::unique_ptr<sw::IContentFileSource> pFileServe =
        pFileServeMount != nullptr ? pFileServeMount->mount( static_cast<int32>( listArgument.size() ), listArgumentPointer.data(), sw::FileUtil::toDiskPath( pApp->activity->internalDataPath ) ) : nullptr;
    if ( pFileServe != nullptr )
        pPackSource = pFileServe.get();
    const sw::IContentFileSource* const pPreviousSource = sw::IContentFileSource::exchangeCurrent( pPackSource );
    (void)sw::AppEntry::run( static_cast<int32>( listArgument.size() ), listArgumentPointer.data() );
    (void)sw::IContentFileSource::exchangeCurrent( pPreviousSource );
    // 게임이 스스로 끝냈으면(종료 메뉴 · 시나리오 끝) 액티비티를 끝내 달라고 하고 글루의 destroyRequested 까지 기다린다(감사 P0-9).
    // android_main 이 먼저 돌아오면 Java 액티비티는 살아 있어 표면 · 수명 콜백이 처리할 스레드 없는 파이프에 쓰고 기다린다(검은 화면 · ANR).
    // 언리얼 AndroidThunkCpp_ForceQuit · 유니티 Application.Quit 의 finish 자리다. 시스템이 먼저 닫았으면(destroyRequested) 바로 지나간다.
    if ( pApp->destroyRequested == 0 )
    {
        ANativeActivity_finish( pApp->activity );
        while ( pApp->destroyRequested == 0 )
        {
            int32                events  = 0;
            android_poll_source* pSource = nullptr;
            if ( ALooper_pollOnce( kWaitForever, nullptr, &events, reinterpret_cast<void**>( &pSource ) ) >= 0 && pSource != nullptr )
                pSource->process( pApp, pSource );
        }
    }
    sw::AndroidWindow::setApplication( nullptr );
}
