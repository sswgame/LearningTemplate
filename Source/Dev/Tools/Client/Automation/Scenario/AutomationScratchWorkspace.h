/**
 * @file AutomationScratchWorkspace.h
 * @brief 시나리오 사본 폴더(`<Scratch>`)를 실제로 만들고, 실행 동안 원본 쓰기를 막는 실행기 쪽 일입니다.
 * @details id 규칙(선언 검사 · 글 안의 id 바꾸기)은 시나리오 형식과 함께 엔진의 `AutomationScratch` 에 있다. 디스크를 지우고 복사하고 쓰기 문을 세우는 일은
 *          실행기만 하므로 개발 도구에 둔다 — 배포 구성에는 없다(언리얼 Automation 의 테스트 픽스처 준비도 Developer 모듈 쪽이다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Content/AssetGUID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct AutomationWriteGuard
     * @brief 자동화 쓰기 문이 지키는 폴더입니다 — 글과, 문을 세울 때 한 번 푼 실제 자리(`ResolvedFolder`).
     * @details 쓰기마다 지킬 폴더 넷(`docs` · `Config` · 시나리오 픽스처 · 콘텐츠 뿌리)을 다시 풀면 쓰기 하나에 폴더 열기 · 실제 자리 읽기가 그만큼 더 든다.
     *          지킬 폴더는 실행 동안 그대로라 문을 세울 때 한 번 푼다. 대상 쪽 실제 자리는 전처럼 쓰기마다 연 핸들에서 읽는다(`FileWriteTarget`).
     */
    struct AutomationWriteGuard
    {
        /** @brief 추적 폴더 하나입니다. */
        struct TrackedFolder
        {
            string_view    _name{}; ///< 프로젝트 루트 기준 이름(오류 글에 쓴다). 정적 표의 글이라 빌려 둔다
            ResolvedFolder _folder{};
        };

        vector<TrackedFolder>  _listTrackedFolder{};      ///< 프로젝트의 추적 폴더(`docs` · `Config`) — 허용 목록 밖은 막는다
        vector<ResolvedFolder> _listAllowedFolder{};      ///< 추적 폴더 안에서 여는 폴더(`Config/Editor`)
        ResolvedFolder         _fixtureRoot{};            ///< 시나리오 픽스처 뿌리
        ResolvedFolder         _goldenFolder{};           ///< 그 안의 골든 폴더(골든 기록 실행만 쓴다)
        ResolvedFolder         _contentRoot{};            ///< 콘텐츠 뿌리 — 그 아래(배포 · 원본 · 개발 전용)는 모두 추적한다
        bool                   _bHasContentRoot{ false }; ///< 지킬 원본(`Content`)이 있다 — 없는 구성(패키지 - 팩만)에는 막을 것이 없다

        /** @brief 프로젝트 뿌리 @p projectRoot · 콘텐츠 뿌리 @p contentRoot 의 지킬 폴더를 지금 한 번 풉니다. */
        [[nodiscard]] static AutomationWriteGuard resolve( const AbsolutePath& projectRoot, const AbsolutePath& contentRoot );
        /**
         * @brief 쓰기 게이트의 판정입니다 — 콘텐츠 뿌리와 이웃 뿌리 아래 쓰기(사본은 실행 뿌리 아래라 뿌리 밖이다)와 프로젝트의 `docs/` · `Config/`(허용 목록 밖) · 시나리오 픽스처(골든 기록 밖)
         *        쓰기를 거절합니다. 그 밖(산출물 · 임시 폴더)은 시나리오의 몫이라 막지 않는다.
         * @details 대상의 실제 자리는 쓰기 입구가 연 폴더 핸들에서 읽은 값(`FileWriteTarget::getRealPath`)이고, 입구는 이 판정을 받은 그 핸들로 쓴다. 디스크를 읽지 않는다.
         */
        [[nodiscard]] expected<void> evaluate( const FileWriteTarget& target ) const;
    };

    // 개발 도구 클라이언트가 기동 범위에 세운다(`DevToolsClientSubsystem::addStartupSubsystems`) — 엔진 서브시스템 칸(SW_SUBSYSTEM_SLOT)은 Engine 이미지의 정적 멤버라 DevTools 가 정의할 수 없다.
    /**
     * @class AutomationScratchSubsystem
     * @brief 사본 폴더를 끝까지 만든 횟수(`AutomationScratchWorkspace::getPrepareCount` — 세대 번호)와 쓰기 문이 지키는 폴더입니다. 엔진 범위 서비스라 엔진 범위와 함께 생기고 사라진다.
     * @details 시나리오 실행기는 단계마다 새로 서므로 실행기 멤버로 두면 번호가 되돌아가 에디터 울타리가 새 사본을 놓친다 — 엔진 범위가 든다.
     *          지킬 폴더도 여기 둔다. 쓰기 게이트는 상태 없는 함수 포인터 칸(`ObserverSlot`)이고 어느 스레드의 쓰기든 부르므로, 문보다 오래 사는 주인이 값을 들고 판정이 사본(공유 포인터)을 받는다.
     */
    class AutomationScratchSubsystem final : public Subsystem
    {
    public:
        atomic<uint64> _prepareCount{ 0 };

        SW_SUBSYSTEM_NAME( "AutomationScratchSubsystem", MemoryTag::EngineMisc );

        /** @brief 쓰기 문이 쓸 지킬 폴더를 바꿔 겁니다(문을 세울 때 — `AutomationScratchWorkspace::registerWriteFilter`). */
        void setWriteGuard( shared_ptr<const AutomationWriteGuard> pGuard );
        /** @brief 건 지킬 폴더입니다. 아직 걸지 않았으면 nullptr 입니다. 쓰기 입구가 어느 스레드에서나 부른다. */
        [[nodiscard]] shared_ptr<const AutomationWriteGuard> getWriteGuard() const;

    private:
        mutable mutex                                       _writeGuardMutex{};
        shared_ptr<const AutomationWriteGuard> _pWriteGuard SW_GUARDED_BY( _writeGuardMutex ){};
    };

    struct AutomationScratchFolder;

    /** @brief 시나리오 사본 폴더를 만들고 쓰기 문을 세웁니다. 상태는 엔진 범위 서비스(사본 횟수)뿐입니다. */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API AutomationScratchWorkspace
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 사본 폴더를 지우고 원본을 복사합니다. 글 파일의 원본 id 는 사본 id 로, 원본의 GUID(`.meta` · 참조 글)는 사본의 GUID 로 바꿉니다.
         * @details 사본은 새 에셋이다 — 원본의 GUID 를 그대로 들면 색인에서 겹치고, 사본끼리 GUID 로 가리킨 참조가 원본을 가리킨다. 사본의 GUID 는 원본 GUID 와 사본 폴더 id 에서 나온다
         *          (`AssetGUID::fromName` — 다시 만들어도 같다). 사본은 이 프로세스의 실행 뿌리 아래(`AssetPaths::getScratchFolderPath`)라 남의 실행 사본과 겹치지 않는다. 끝난 실행의 사본은 그 실행 뿌리째 `OutputCleanup` 이 거둔다.
         * @return 선언이 틀렸거나 원본이 없거나 지우기 · 복사 · 쓰기가 실패하면 오류입니다(시나리오는 시작하지 않는다 — 원본에 쓰는 길로 돌아가지 않는다).
         */
        [[nodiscard]] static expected<void> prepare( const AutomationScratchFolder& folder );
        /**
         * @brief 끝난 시나리오의 사본 폴더를 지웁니다(체인의 다음 단계 앞 — `AutomationSessionSubsystem::startStage`).
         * @details 이 프로세스의 사본은 색인 · Quick Open 에 보인다. 남기면 뒤 단계가 원본과 같은 파일 이름의
         *          사본을 집었다(editor.sequencer_keys 가 save_round_trip_sequencer 의 사본을 열었다). 언리얼 자동화 테스트도 픽스처를 테스트 끝에 거둔다. 못 지우면 경고가 남고 false 다.
         */
        static bool discard( const AutomationScratchFolder& folder );
        /**
         * @brief 사본 폴더를 끝까지 만든 횟수입니다(`prepare` 성공마다 하나 오른다). 사본을 만든 뒤 OS 파일 감시가 그 쓰기를 알려야 한다 — 에디터가 이 번호가 바뀌면
         *        감시 울타리를 다시 세운다(`AssetHotReloadSubsystem` 의 시작 차단 조건).
         */
        [[nodiscard]] static uint64 getPrepareCount();
        /**
         * @brief 쓰기 입구 게이트를 세우고 그 토큰을 돌려줍니다 — 실행기가 시나리오를 시작할 때 받아 쥐고, 토큰이 사라지면 게이트가 걷힌다(`FileWritePolicy::registerWriteFilter`).
         *        시나리오는 한 프로세스에서 차례로 돌므로 게이트는 하나다 — 쥔 채 또 부르면 이중 등록 단언이다.
         * @details 게이트가 서 있는 동안 콘텐츠 루트(`Content/`) 아래로 가는 모든 파일 쓰기(저장 · Quick Open 으로 연 원본 포함)는 오류와 함께 거절된다.
         *          프로젝트 루트의 추적 폴더 `docs/` · `Config/` 도 같은 문이 막는다(`Config/Editor/` 만 허용 목록 — 에디터 설정 저장 길). 사본(작업 도메인)은 콘텐츠 루트 밖이라 열려 있다.
         *          지킬 폴더의 실제 자리는 여기서 한 번 풀어 `AutomationScratchSubsystem` 에 둔다(`AutomationWriteGuard`) — 실행 중에 지킬 폴더의 링크를 바꾸는 일은 없다.
         */
        [[nodiscard]] static FileWritePolicy::WriteFilterSubscription registerWriteFilter();

    private:
        /** @brief 글 @p text 안의 GUID 글 표기(앞뒤가 글자 · 숫자가 아닌 소문자 16진 32 자) 가운데 @p mapGUID 에 있는 것을 바꿉니다. */
        FUNCTION( TestCallable )
        static string rebaseIdentities( string_view text, const unordered_map<AssetGUID, AssetGUID>& mapGUID );
    };
} // namespace sw
