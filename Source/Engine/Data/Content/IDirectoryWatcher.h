/**
 * @file IDirectoryWatcher.h
 * @brief 디스크의 콘텐츠 폴더가 바뀌면 알리는 확장점(`IDirectoryWatcher`)입니다. 개발 도구가 호스트 범위에 건다 — 배포 빌드에는 없다(찾으면 nullptr).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    class Subscription;

    /**
     * @class IDirectoryWatcher
     * @brief 기능 · 게임이 자기 데이터 폴더의 다시 읽기를 걸 때 찾는 감시 창구입니다(`GameInstanceSubsystem::findSubsystem<IDirectoryWatcher>()`).
     * @details 감시 자체(OS 파일 감시 · 분배)는 개발 도구(`DevTools`)의 것이다 — 기능 쪽은 `#if` 없이 찾아보고, 없으면 감시하지 않는다(배포 · 팩 데이터).
     *          게임 · 에디터 모듈의 범위에는 엔진 서브시스템 칸(`GameVisible`)으로 걸린다 — 호스트 범위에 걸기만 하면 모듈에 닿지 않아 데이터 다시 읽기가 조용히 꺼졌다.
     *          알림은 게임 스레드의 프레임 끝에 바뀐 감시마다 한 번이다.
     */
    class SW_API IDirectoryWatcher
    {
    public:
        using ChangedDelegate = Delegate<void()>;
        using DevService      = build::PresentInDev<IDirectoryWatcher>; ///< 거는 쪽이 개발 도구뿐이라 배포는 조회도 없다

        /**
         * @brief 에셋 폴더 @p folderID 아래 확장자 @p listExtension 의 파일이 바뀌면 @p onChanged 를 부르게 합니다. 구독이 사라지면 멈춘다.
         * @details 디스크 폴더는 나열과 같은 규칙으로 푼다(`AssetPaths::collectLooseFolders` - 도메인 없는 폴더는 검색 순서의 모든 도메인). 예전에는 부르는 쪽이 필수 파일의
         *          낱개 자리에서 폴더를 거꾸로 찾아 디스크 경로로 넘겼다.
         * @return 낱개 폴더가 없거나(팩 데이터) 감시를 시작하지 못하면(이 플랫폼에 감시자 없음) 빈 구독입니다(이유는 로그).
         */
        [[nodiscard]] virtual Subscription watchAssetFolder( string_view folderID, const vector<string>& listExtension, const ChangedDelegate& onChanged ) = 0;

        SW_SUBSYSTEM_SLOT( IDirectoryWatcher, Optional, GameVisible );

    protected:
        ~IDirectoryWatcher() = default;
    };
} // namespace sw
