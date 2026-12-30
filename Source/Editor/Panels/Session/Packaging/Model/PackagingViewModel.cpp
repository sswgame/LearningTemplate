#include "pch.h"

#include "Editor/Panels/Session/Packaging/Model/PackagingViewModel.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Job/EditorExternalToolJob.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"

#include "sw/config/BuildTarget.gen.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 진입점 스크립트 명령입니다(`py -3 -m Scripts build-package`). */
        constexpr const utf8* kScriptsCommand = "build-package";
        /** @brief 진입점이 받는 플랫폼 이름입니다(`--platform`, `build_package.py` 의 `MAP_PLATFORM_PRESET`). 맨 앞이 이 호스트다. */
        constexpr const utf8* kArrPlatform[] = { "Desktop", "Web", "Android" };
        /** @brief 진입점이 고르게 하는 타깃입니다(`--target`, 철자는 `BuildTargetInfo::getName`). */
        constexpr BuildTarget kArrTarget[] = { BuildTarget::Client, BuildTarget::Server };
        /** @brief 백엔드 고르기의 맨 앞 칸("프리셋 기본값")입니다. 나머지 칸은 백엔드 기술자 표의 이름이다(`--rhi` · `SW_SHIPPING_RHI_BACKEND`). */
        constexpr const utf8* kPresetDefaultBackend = "(preset default)";

        struct PackagingViewModelInternal
        {
            static constexpr string_view kPrefix     = "[package] ";
            static constexpr string_view kStepWord   = "step ";
            static constexpr string_view kDoneWord   = "done ";
            static constexpr string_view kFailedWord = "FAILED ";

            /** @brief `k/n <단계>` 를 읽습니다. */
            [[nodiscard]] static bool parseStep( string_view body, PackagingViewModel::Progress& inoutProgress )
            {
                uint64           stepIndex = 0;
                uint64           stepCount = 0;
                string_view      rest;
                constexpr uint64 kMaxStep            = std::numeric_limits<uint32>::max();
                const bool       bMalformedStepIndex = StringUtil::parseDecimalPrefix( body, stepIndex, rest, kMaxStep ) == false || rest.empty() || rest.front() != '/';
                if ( bMalformedStepIndex )
                    return false;
                const bool bMalformedStepCount = StringUtil::parseDecimalPrefix( rest.substr( 1 ), stepCount, rest, kMaxStep ) == false || stepIndex == 0 || stepCount < stepIndex;
                if ( bMalformedStepCount )
                    return false;
                inoutProgress._stepIndex = static_cast<uint32>( stepIndex );
                inoutProgress._stepCount = static_cast<uint32>( stepCount );
                inoutProgress._stepName  = string{ StringUtil::trim( rest ) };
                inoutProgress._state     = RunState::Running;
                return true;
            }

            /** @brief `<폴더> <바이트>` 를 읽습니다. 폴더에 공백이 있을 수 있어 바이트는 마지막 낱말이다. */
            [[nodiscard]] static bool parseDone( string_view body, PackagingViewModel::Progress& inoutProgress )
            {
                const size_t lastSpace = body.find_last_of( ' ' );
                if ( lastSpace == string_view::npos )
                    return false;
                uint64 byteCount = 0;
                if ( StringUtil::parseDecimalDigits( body.substr( lastSpace + 1 ), byteCount ) == false )
                    return false;
                inoutProgress._outputFolder = string{ body.substr( 0, lastSpace ) };
                inoutProgress._byteCount    = byteCount;
                inoutProgress._stepIndex    = inoutProgress._stepCount;
                inoutProgress._state        = RunState::Succeeded;
                return true;
            }

            /** @brief `<단계> <이유>` 를 읽습니다. */
            [[nodiscard]] static bool parseFailed( string_view body, PackagingViewModel::Progress& inoutProgress )
            {
                const size_t space      = body.find( ' ' );
                inoutProgress._stepName = string{ body.substr( 0, space ) };
                inoutProgress._failure  = space == string_view::npos ? string{} : string{ body.substr( space + 1 ) };
                inoutProgress._state    = RunState::Failed;
                return true;
            }

            // `[package] step k/n <단계>` · `[package] done <폴더> <바이트>` · `[package] FAILED <단계> <이유>` 줄을 읽습니다. 다른 줄은 지나칩니다.
            /** @brief 줄 하나를 @p inoutProgress 에 반영합니다. 진입점의 줄이면 true 입니다. */
            static bool parseLine( string_view line, PackagingViewModel::Progress& inoutProgress )
            {
                using Internal            = PackagingViewModelInternal;
                const string_view trimmed = StringUtil::trim( line );
                if ( StringUtil::startsWith( trimmed, Internal::kPrefix ) == false )
                    return false;
                const string_view body = trimmed.substr( Internal::kPrefix.size() );
                if ( StringUtil::startsWith( body, Internal::kStepWord ) )
                    return Internal::parseStep( body.substr( Internal::kStepWord.size() ), inoutProgress );
                if ( StringUtil::startsWith( body, Internal::kDoneWord ) )
                    return Internal::parseDone( body.substr( Internal::kDoneWord.size() ), inoutProgress );
                if ( StringUtil::startsWith( body, Internal::kFailedWord ) )
                    return Internal::parseFailed( body.substr( Internal::kFailedWord.size() ), inoutProgress );
                return false;
            }

            /**
             * @brief 끝난 실행의 출력 전부를 읽습니다.
             * @details 끝 줄 없이 끝났으면(파이썬을 못 띄움 · 예외) 종료 코드로 실패를 정하고 이유에 마지막 줄을 둔다. @p exitCode 가 없으면(띄우지 못함 · 기다리지 못함) 0 이 아닌 것과 같다.
             */
            static PackagingViewModel::Progress parseOutput( const vector<string>& listLine, const optional<int32> exitCode )
            {
                PackagingViewModel::Progress progress{};
                for ( const string& line : listLine )
                {
                    (void)parseLine( line, progress ); // 진입점이 찍지 않은 줄(빌드 · 쿠커 출력)은 지나친다
                }
                const bool bFinishedWithoutResult = progress._state == RunState::Idle || progress._state == RunState::Running;
                const bool bSucceededWithError    = progress._state == RunState::Succeeded && exitCode != 0;
                if ( bFinishedWithoutResult || bSucceededWithError )
                {
                    progress._state   = RunState::Failed;
                    progress._failure = listLine.empty() ? string{ "the packaging script printed nothing (is Python on PATH?)" } : listLine.back();
                }
                return progress;
            }
        };
    } // namespace

    PackagingViewModel::PackagingViewModel()
        : _pJob{ make_unique<EditorExternalToolJob>() }
        , _listLine{}
        , _outputFolder{} // 비면 진입점의 기본 산출 폴더(`build_package.py --output` 의 기본값이 원본이다)
        , _progress{}
        , _platformIndex{ 0 }
        , _targetIndex{ 0 }
        , _rhiIndex{ 0 }
        , _bSkipBuild{ SW_FALSE }
        , _bSkipCook{ SW_FALSE }
    {
    }

    PackagingViewModel::~PackagingViewModel()
    {
        if ( _pJob != nullptr )
            _pJob->cancelAndWait();
    }

    void PackagingViewModel::cancelAndWait()
    {
        _pJob->cancelAndWait();
    }

    bool PackagingViewModel::isBusy() const
    {
        return _pJob->isPending();
    }

    uint32 PackagingViewModel::getPlatformCount()
    {
        return static_cast<uint32>( SW_COUNT_OF( kArrPlatform ) );
    }

    const utf8* PackagingViewModel::getPlatformName( uint32 index )
    {
        return kArrPlatform[index];
    }

    uint32 PackagingViewModel::getTargetCount()
    {
        return static_cast<uint32>( SW_COUNT_OF( kArrTarget ) );
    }

    const utf8* PackagingViewModel::getTargetName( uint32 index )
    {
        return BuildTargetInfo::getName( kArrTarget[index] );
    }

    uint32 PackagingViewModel::getBackendCount()
    {
        return static_cast<uint32>( SW_COUNT_OF( RHIBackendInfoTable::kArrInfo ) + 1 );
    }

    const utf8* PackagingViewModel::getBackendName( uint32 index )
    {
        return index == 0 ? kPresetDefaultBackend : RHIBackendInfoTable::kArrInfo[index - 1]._pName;
    }

    bool PackagingViewModel::isErrorLine( string_view line )
    {
        // 낱말 "error" 가 든 줄이 아니라 도구가 오류로 찍은 줄만이다(감사 E-15) — "0 errors" · "error_log.cpp" 를 빨갛게 칠하지 않는다.
        // 진입점의 실패 줄(`[package] failed`), ninja 의 `FAILED:`, 컴파일러 · 링커 · 파이썬의 `error:` · `: error ` · `error C1234` · `error LNK1234` · `Error:` 꼴이다.
        Progress progress{};
        if ( PackagingViewModelInternal::parseLine( line, progress ) && progress._state == RunState::Failed )
            return true;
        const string_view trimmed    = StringUtil::trim( line );
        const bool        bErrorLine = StringUtil::startsWith( trimmed, "FAILED:" ) || StringUtil::startsWith( trimmed, "error:" ) || StringUtil::startsWith( trimmed, "Error:" );
        if ( bErrorLine )
            return true;
        return StringUtil::contains( line, ": error ", TextCase::Exact ) || StringUtil::contains( line, ": error:", TextCase::Exact ) || StringUtil::contains( line, ": fatal error", TextCase::Exact );
    }

    Process::Command PackagingViewModel::makeCommand() const
    {
        Process::Command command      = EditorExternalToolJob::makeScriptsCommand( kScriptsCommand );
        vector<string>&  listArgument = command._listArgument;
        listArgument.insert( listArgument.end(), { "--platform", kArrPlatform[_platformIndex] } );
        if ( isDesktopPlatform() )
            listArgument.insert( listArgument.end(), { "--target", BuildTargetInfo::getName( kArrTarget[_targetIndex] ) } );
        if ( isDesktopPlatform() && _rhiIndex > 0 )
            listArgument.insert( listArgument.end(), { "--rhi", getBackendName( _rhiIndex ) } );
        // 더 큰 실행의 일부(백엔드별 체인)면 실행 뿌리 아래에 둔다 — 동시에 도는 형제가 한 산출 폴더의 팩을 함께 쓰다 WinError 32 로 졌다(버그 리포트와 같은 규칙).
        const ProcessRoots& roots = ProcessRoots::get();
        if ( _outputFolder.empty() == false )
            listArgument.insert( listArgument.end(), { "--output", _outputFolder } );
        else if ( roots._bRunFromParent )
            listArgument.insert( listArgument.end(), { "--output", roots._run.join( "Packages" ).str() } );
        if ( _bSkipBuild == SW_TRUE )
        {
            listArgument.push_back( "--skip-build" );
            // 빌드를 건너뛰면 이 에디터의 Bin 을 스테이징한다(그 타깃의 Shipping 빌드가 없어도 흐름을 볼 수 있다). 다른 플랫폼은 그 프리셋의 Bin 이다 — 이 에디터의 산출물이 아니다.
            if ( isDesktopPlatform() )
                listArgument.insert( listArgument.end(), { "--bin-dir", string( PathUtil::getFolderPart( FileUtil::getExecutablePath().str() ) ) } );
        }
        if ( _bSkipCook == SW_TRUE )
            listArgument.push_back( "--skip-cook" );
        return command;
    }

    bool PackagingViewModel::startPackaging()
    {
        const Process::Command command = makeCommand();
        if ( _pJob->request( command, ProcessRoots::get()._project.str() ) == false )
            return false;
        _listLine.clear();
        _liveLineCount   = 0;
        _progress        = Progress{};
        _progress._state = RunState::Running;
        SW_LOG_INFO_ID( "PackagingPanel.PackagingStarted", "Packaging started: %#", command.toCommandLine() );
        return true;
    }

    void PackagingViewModel::update()
    {
        EditorExternalToolResult result{};
        if ( _pJob->take( result ) != AsyncLoadState::Ready )
        {
            // 도는 동안의 줄을 바로 보인다(감사 E-15) — 단계 줄(`[package] step k/n`)이 오면 진행도도 따라간다. 끝난 결과가 모든 줄과 판정으로 바꾼다.
            if ( _progress._state != RunState::Running )
                return;
            const size_t lineCountBefore = _listLine.size();
            _pJob->takeLines( _listLine );
            _liveLineCount += static_cast<uint32>( _listLine.size() - lineCountBefore );
            for ( size_t lineIndex = lineCountBefore; lineIndex < _listLine.size(); ++lineIndex )
            {
                (void)PackagingViewModelInternal::parseLine( _listLine[lineIndex], _progress ); // 진입점이 찍지 않은 줄(빌드 · 쿠커 출력)은 지나친다
            }
            if ( _progress._state != RunState::Running )
                _progress._state = RunState::Running; // 판정(성공 · 실패)은 종료 코드와 함께 끝난 결과가 한다
            return;
        }
        _listLine             = std::move( result._listLine );
        _progress             = PackagingViewModelInternal::parseOutput( _listLine, result._exitCode );
        const bool bSucceeded = _progress._state == RunState::Succeeded;
        if ( bSucceeded )
            SW_LOG_INFO_ID( "Packaging.Done", "Packaging done: %# (%# bytes)", _progress._outputFolder, _progress._byteCount );
        else
            SW_LOG_WARNING_ID( "PackagingPanel.PackagingFailed", "Packaging failed at '%#': %#", _progress._stepName, _progress._failure );
    }

    bool PackagingViewModel::openOutputFolder() const
    {
        return EditorAssetFileCommands::showInFileExplorer( _progress._outputFolder );
    }

    float32 PackagingViewModel::Progress::computeFraction() const
    {
        if ( _state == RunState::Succeeded || _state == RunState::Failed )
            return 1.0f;
        if ( _stepCount == 0 )
            return 0.0f;
        // 시작한 단계는 반쯤 온 것으로 본다 — 단계 안의 진행은 줄로 오지 않는다.
        return ( static_cast<float32>( _stepIndex ) - 0.5f ) / static_cast<float32>( _stepCount );
    }
} // namespace sw::editor
