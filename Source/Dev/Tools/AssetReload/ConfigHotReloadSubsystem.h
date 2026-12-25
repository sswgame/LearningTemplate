/**
 * @file ConfigHotReloadSubsystem.h
 * @brief 실행 중 `Config/` 의 설정 JSON 이 바뀌면 다시 읽습니다(개발 빌드만 — 배포 빌드는 이 폴더를 짓지 않는다).
 * @details 엔진 서브시스템이라 App · 전용 서버 · 편집기가 모두 같다.
 *          - 호스트 설정(`ConfigSubsystem` 가 파일에서 읽은 것)은 `ConfigSubsystem::reloadConfigFile` 이 제자리에서 다시 읽고 알린다.
 *          - 그 밖의 파일은 등록된 처리기(`registerFileHandler`)가 맡는다 — 편집기는 도구 기본값 파일을 여기에 건다.
 *          - 앱이 다시 쓰는 파일(`EditorPreferences.json` · 레이아웃)은 처리기가 맡지 않으면 지나간다(`NotTracked`).
 *          언리얼 DirectoryWatcher 모듈 + 설정 리로드와 같은 나눔이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    class ConfigSubsystem;
    class DiskPath;
    class FileChangeWatcher;
    struct FileChangeEvent;

    /** @brief 설정 파일 하나를 맡는 처리기입니다. 맡은 파일이 아니면 `NotTracked` 를 돌려준다. */
    using ConfigFileReloadDelegate = Delegate<ReloadResult( string_view fullPath )>;

    /** @class ConfigHotReloadSubsystem @brief `Config/` 감시와 설정 파일 리로드입니다. */
    class SW_DEV_TOOLS_API ConfigHotReloadSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ConfigReload" );
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules; ///< 에디터 도구 시드 · 프로젝트 설정 창이 리로드를 건다

        /** @param configManager 호스트 설정의 주인 — 이 서브시스템보다 먼저 서고 늦게 사라진다(의존 칸). */
        ConfigHotReloadSubsystem( ConfigSubsystem& configManager, FileChangeWatcher& fileWatch );
        ~ConfigHotReloadSubsystem() override;
        ConfigHotReloadSubsystem( const ConfigHotReloadSubsystem& )            = delete;
        ConfigHotReloadSubsystem& operator=( const ConfigHotReloadSubsystem& ) = delete;

        /** @brief 프로젝트의 `Config/` 를 감시하기 시작합니다. 폴더가 없으면 꺼진 채로 둔다(기동을 멈추지 않는다). */
        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 호스트 설정 밖의 파일을 맡는 처리기를 겁니다. 구독이 사라지면 빠진다. */
        [[nodiscard]] Subscription registerFileHandler( const ConfigFileReloadDelegate& handler );

        /**
         * @brief 방금 저장한 파일 하나를 감시를 기다리지 않고 다시 읽습니다 — 호스트 설정이면 `ConfigSubsystem` 가, 아니면 처리기가 읽습니다. 설정 화면의 저장이 부른다.
         * @details 결과와 걸린 시간은 감시 길과 같은 본문(`reloadAndRecord`)이 리로드 집계에 적는다 — `Config/` 밖의 파일(팩 매니페스트의 엔진 설정)과 감시가 꺼진 호스트의 저장도 `reload.status` 에 보인다.
         *          읽은 내용은 기억해 두어, 그 저장의 감시 사건이 같은 내용을 한 번 더 읽지 않는다(`onConfigFileChanged`).
         * @return 다시 읽었으면 `Reloaded`, 맡은 곳이 없으면 `NotTracked`, 깨진 파일이면(오류를 남기고 이전 값을 지켰다) `Failed`
         */
        [[nodiscard]] ReloadResult reloadChangedFile( const DiskPath& filePath );

        /**
         * @brief `Config/` 감시의 사건 묶음을 처리합니다. 감시 대리자가 부른다(게임 스레드의 프레임 끝).
         * @details 지운 사건은 건너뛴다. 저장한 쪽이 이미 반영한 내용 그대로인 파일(`reloadChangedFile`)도 건너뛴다 — 저장 한 번에 설정을 두 번 읽고 두 번 알리지 않는다.
         *          바깥 도구의 저장은 내용이 같아도 다시 읽는다(기억하는 것은 이 프로세스가 반영한 저장뿐이다).
         */
        void onConfigFileChanged( const vector<FileChangeEvent>& listEvent );

    private:
        /** @brief 파일 하나를 다시 읽고 결과 · 걸린 시간을 리로드 집계에 적습니다. 설정 리로드의 결과를 적는 한 곳이다. */
        [[nodiscard]] ReloadResult reloadAndRecord( const DiskPath& filePath );
        /** @brief @p filePath 의 내용이 저장한 쪽이 반영한 그대로면 true 입니다. 달라졌을 때 기억을 지우는 것은 부르는 쪽(`onConfigFileChanged`)이다. */
        [[nodiscard]] bool isSavedContent( const DiskPath& filePath ) const;

    private:
        ConfigSubsystem&   _configManager;
        FileChangeWatcher& _fileWatch;
        Subscription       _configWatch; ///< 설정 폴더 감시 구독
        /** @brief 처리기 목록입니다 — 공용 멀티캐스트라 처리기가 순회 중 자기 구독을 놓아도 순회가 끝난 뒤 빠진다. 먼저 맡은 처리기에서 멈춘다(`broadcastUntil`). */
        MulticastDelegate<ReloadResult( string_view )> _fileHandlers;
        /** @brief 저장한 쪽이 반영한 파일(비교용 디스크 경로)의 내용 해시입니다. 도장이 아니라 내용이라 같은 틱 · 같은 크기의 바깥 다시 쓰기를 가른다(에셋 쪽 `AssetHotReloadSubsystem::applySavedAsset` 과 같은 규칙). */
        unordered_map<string, uint64> _mapSavedContentHash;
    };
} // namespace sw
