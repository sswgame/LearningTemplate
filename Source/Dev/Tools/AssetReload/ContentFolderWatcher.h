/**
 * @file ContentFolderWatcher.h
 * @brief 콘텐츠 폴더 감시 확장점(`IDirectoryWatcher`)의 개발 도구 구현입니다 — 파일 감시 창구(`FileChangeWatcher`)에 폴더 구독을 건다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Content/IDirectoryWatcher.h"

namespace sw
{
    class FileChangeWatcher;
    struct FileChangeEvent;

    /**
     * @class ContentFolderWatcher
     * @brief 개발 도구 진입점(`DevToolsHostSubsystem`)이 값으로 들고 호스트 범위에 `IDirectoryWatcher` 로 건다. 프레임 끝에 `update` 가 쌓인 변경을 알린다.
     */
    class SW_DEV_TOOLS_API ContentFolderWatcher final : public IDirectoryWatcher
    {
    public:
        /** @brief @p fileWatch 는 이것보다 오래 산다(호스트 개발 계층). */
        explicit ContentFolderWatcher( FileChangeWatcher& fileWatch );
        ~ContentFolderWatcher();
        ContentFolderWatcher( const ContentFolderWatcher& )            = delete;
        ContentFolderWatcher& operator=( const ContentFolderWatcher& ) = delete;

        [[nodiscard]] Subscription watchAssetFolder( string_view folderID, const vector<string>& listExtension, const ChangedDelegate& onChanged ) override;
        /** @brief 이번 프레임에 바뀐 감시의 알림을 부릅니다(게임 스레드, 프레임 끝 — `FileChangeWatcher::update` 뒤). */
        void update();

    private:
        struct Watch;
        void releaseWatch( uint64 id );

    private:
        FileChangeWatcher&           _fileWatch;
        vector<unique_ptr<Watch>>    _listWatch;
        IDAllocator<uint64>          _watchIDAllocator;
        uint8                        _bTypeSourceArmed : 1;                                                                                                                 ///< 첫 `update` 에서 팩 매니페스트 종류 칸이 감시를 다시 걸게 했다
        uint8                        _bInBroadcast     : 1;                                                                                                                 ///< `update` 가 알림을 부르는 중 — 그동안 풀린 감시는 지우지 않고 표시만 한다(부르는 중인 델리게이트를 지우지 않게)
        Subscription::Target<uint64> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &ContentFolderWatcher::releaseWatch, this ) }; ///< 맨 끝 — 먼저 사라져 남은 구독을 끊는다
    };
} // namespace sw
