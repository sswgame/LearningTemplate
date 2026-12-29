/**
 * @file FileSession.h
 * @brief 프로세스 파일 세션입니다. 이 프로세스가 디스크에 남기는 임시 · 복구 기록의 주인이 살아 있는지를 OS 가 쥔 잠금으로 가린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    struct ProcessRoots;

    /**
     * @class FileSession
     * @brief 세션 폴더 `<뿌리>/<세션 id>/` 와 그 안의 잠금 파일입니다. 잠금은 OS 배타 잠금이라 프로세스가 크래시 · 강제 종료로 끝나도 커널이 푼다.
     * @details 주인이 살았는지는 그 세션의 잠금을 잡을 수 없는지로 정한다. pid 는 OS 가 다시 써서 죽은 주인이 살아 보이거나(잔재가 영영 남는다) 그 반대가 된다.
     *          세션 id 는 OS 난수 64 비트의 16 진 글이고 뜻을 읽지 않는다.
     *          원자적 쓰기는 대상 옆에 임시를 만들기 전에 그 경로를 세션 기록에 덧붙이고(`beginTemp`), 바꿔 끼우거나 지운 뒤 지움 표시를 덧붙인다(`endTemp`).
     *          진행 중인 임시가 없어지면 기록을 비운다. 기동은 주인이 끝난 세션마다 기록에 남은 임시 가운데 지금도 있는 파일만 지운다(`recoverAbandoned`) — 기록이
     *          소유 증거라 파일 이름을 읽지 않는다. 다른 복구 기록(파일 트랜잭션 저널 · 저장 잠금 장부 · 자동 저장 넘겨받기 · 산출물 폴더의 버릴 더미)도 세션 폴더에 두고,
     *          그 주인이 끝난 세션의 잠금을 쥔 채 거둔다.
     *          SQLite 의 롤백 기록 + 파일 잠금, 언리얼 `FPlatformProcess` 의 프로세스 간 잠금 · `Saved` 폴더 잠금과 같은 자리다. Git 의 `.lock` 은 파일이 있는지가 잠금이라
     *          주인이 죽으면 사람이 지워야 한다. 그 꼴을 피한다.
     *          스레드: `beginTemp` · `endTemp` 는 어느 스레드에서나 부른다. `open` · `close` 는 한 스레드가 부른다.
     */
    class SW_API FileSession final
    {
    public:
        /**
         * @brief 이 플랫폼이 OS 파일 잠금으로 세션 주인이 끝났는지 가리는가입니다.
         * @details 웹은 탭 하나가 프로세스 하나라 잠글 상대가 없고 잠금이 늘 성공한다(`PlatformFileUtil::createExclusiveFile`). 그 위에서 회수하면 자기 세션을 끝난 세션으로 거둔다.
         *          그래서 거짓이면 기록하지 않고(`get` 이 세션 폴더를 열지 않는다) 회수(`recoverAbandoned`)도 하지 않는다.
         */
#if defined( SW_PLATFORM_WEB )
        static constexpr bool kHasProcessFileLock = false;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        static constexpr bool kHasProcessFileLock = true;
#else
    #error "Unsupported platform"
#endif
        /** @brief 세션 폴더 안의 잠금 파일입니다. 주인이 OS 배타 잠금으로 쥐고 자기 세션 id 를 적는다. */
        static constexpr const utf8* kLockFileName = "session.lock";
        /** @brief 세션 폴더 안의 원자적 쓰기 기록입니다. 줄마다 `+<임시 경로>` 이나 `-<임시 경로>` 다. */
        static constexpr const utf8* kWriteJournalFileName = "writes.journal";

        FileSession();
        /** @brief 핸들을 닫습니다(`close`). */
        ~FileSession();
        FileSession( const FileSession& )            = delete;
        FileSession& operator=( const FileSession& ) = delete;

        /**
         * @brief 이 프로세스의 세션입니다. 처음 부를 때 `getDefaultRoot` 아래에 열고, 주인이 끝난 세션의 남은 임시를 거둔다(엔진 기동 `Engine::initialize` 가 먼저 부른다).
         * @details 소스 트리에서 열지 못하면 멈춘다. 배포본 · `kHasProcessFileLock` 가 거짓인 플랫폼은 열지 않은 세션으로 잇는다(`isOpen` 이 거짓, 임시 이름만 짓는다).
         *          내리지 않는다. 정적 소멸 중의 쓰기도 기록해야 하고, 잠금은 프로세스가 끝날 때 커널이 푼다. 남은 폴더는 다음 기동이 지운다.
         */
        [[nodiscard]] static FileSession& get();
        /** @brief 이 프로세스의 세션 폴더 뿌리입니다(`makeRoot( ProcessRoots::get() )`). */
        [[nodiscard]] static AbsolutePath getDefaultRoot();

        /**
         * @brief @p root 아래에 새 세션 폴더를 만들고 잠금을 쥡니다. 이미 열었으면 오류입니다.
         * @details 잠금 파일을 잠근 뒤 id 를 적는다. 회수는 빈 잠금 파일을 만드는 중으로 보고 건드리지 않는다(POSIX 는 만들기와 잠그기가 두 호출이다).
         */
        [[nodiscard]] expected<void> open( const AbsolutePath& root );
        /** @brief 열려 있으면 true 입니다. */
        [[nodiscard]] bool isOpen() const;
        /** @brief 세션 id 입니다(16 진 16 자). 만들 때 정하고 `open` 이 새로 정한다. 열지 않은 세션도 임시 이름에 쓴다. */
        [[nodiscard]] const string& getID() const { return _id; }
        /** @brief 세션 폴더입니다. 열기 전에는 빈 경로입니다. */
        [[nodiscard]] const AbsolutePath& getFolder() const { return _folder; }

        /**
         * @brief 원자적 쓰기의 새 임시 경로 `<대상>.<세션 id>_<번호>.tmp` 를 짓고, 기록에 덧붙인 뒤 돌려줍니다. 대상 옆이라 바꿔 끼우기가 같은 볼륨의 이름 바꾸기다.
         * @details 이름의 세션 id 는 겹치지 않게 하려는 것뿐이다. 다른 세션 · 사용자가 같은 경로를 만들 수 없어, 회수가 기록에 적힌 경로만 지우면 남의 파일에 닿지 않는다.
         *          끝은 `.tmp` 라 팩 제외 규칙 `*.tmp` 에 걸린다(Godot 의 곁 임시 파일과 같다).
         *          열지 않은 세션은 기록 없이 이름만 짓는다. 그 임시는 쓰다 죽으면 남는다(회수할 기록이 없다).
         * @return 열린 세션이 기록하지 못했으면(줄 바꿈이 든 경로는 늘) 오류입니다. 그때는 임시를 만들지 않는다.
         */
        [[nodiscard]] expected<AbsolutePath> beginTemp( const AbsolutePath& targetPath );
        /** @brief `beginTemp` 의 임시를 바꿔 끼웠거나 지웠습니다. 지움 표시를 덧붙이고, 진행 중인 임시가 없으면 기록을 비운다. 이 세션이 시작하지 않은 경로는 무시한다. */
        void endTemp( const AbsolutePath& tempPath );
        /** @brief 바꿔 끼우지 않을 임시를 지우고 `endTemp` 합니다. 지우지 못하면 기록에 남겨 이 프로세스가 끝난 뒤 회수가 지운다. */
        void discardTemp( const AbsolutePath& tempPath );

        /** @brief @p root 아래 주인이 끝난 세션의 남은 임시만 거둡니다(기록 주인 없음 — 기동). 다른 기록이 남은 세션 폴더는 그 주인이 거둘 때까지 둔다. */
        static void recoverAbandoned( const AbsolutePath& root ) { recoverAbandonedWith( root, nullptr, nullptr ); }
        /**
         * @brief @p root 아래 주인이 끝난 세션(잠금을 잡을 수 있는 폴더)마다 잠금을 쥔 채 기록에 남은 임시를 지우고 @p recoverRecords( 세션 폴더 ) 를 부릅니다.
         *        그 뒤 잠금 파일 말고 남은 것이 없으면 폴더를 지운다. 기록 주인이 거두지 못한 것이 남으면 폴더를 두고 다음 회수가 다시 본다.
         * @details 잠금은 @p recoverRecords 가 돌아올 때까지 쥔다 — 같은 끝난 세션을 두 회수자(동시에 기동한 두 에디터)가 함께 넘겨받거나 지우지 않고, 잡은 쪽만 거둔다.
         *          잡지 못한 세션(주인이 살아 있거나 다른 회수자가 쥐었다)은 건너뛴다. 주인이 살았는지 따로 묻는 입구는 두지 않는다 — 묻고 난 뒤 넘겨받으면 그 사이에 둘이 함께 넘겨받는다.
         *          임시는 기록에 `+` 로 적혔고 `-` 가 없으며 지금 있는 일반 파일일 때만 지운다. 덧붙이다 끊긴 마지막 줄(줄 바꿈 없음)은 그 임시를 아직 만들지 않은 줄이다.
         *          `kHasProcessFileLock` 가 거짓이면 아무것도 하지 않는다.
         * @param recoverRecords `void( const AbsolutePath& sessionFolder )` 함수 · 함수 객체입니다. 그 세션의 기록(자동 저장 · 저널 · 장부 · 버릴 더미)을 거둔다.
         */
        template <typename Func>
        static void recoverAbandoned( const AbsolutePath& root, Func&& recoverRecords )
        {
            using FuncType = std::remove_reference_t<Func>;
            recoverAbandonedWith( root, []( void* pContext, const AbsolutePath& sessionFolder )
            { ( *static_cast<FuncType*>( pContext ) )( sessionFolder ); },
                                  const_cast<void*>( static_cast<const void*>( std::addressof( recoverRecords ) ) ) );
        }

    private:
        friend struct FileSessionTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 기록 주인 함수입니다(`recoverAbandoned` 의 함수 객체를 문맥 포인터로 넘긴다 — `FileUtil::forEachFolderEntry` 와 같은 꼴). */
        using RecordRecoverFunction = void ( * )( void* pContext, const AbsolutePath& sessionFolder );

        static void recoverAbandonedWith( const AbsolutePath& root, RecordRecoverFunction recoverRecords, void* pContext );
        /**
         * @brief @p roots 의 세션 폴더 뿌리 `<_state>/Sessions` 입니다. 소스 트리(에디터 · 개발 실행)는 빌드 구성 · 실행 파일이 함께 쓰고 콘텐츠와 같은 볼륨이다 — 복구 기록(저널 · 자동 저장)은
         *        지우면 잃는 상태라 파생물이 아니고, 프리셋 폴더를 지워도 남으며 구성끼리 서로의 끝난 세션을 거둔다.
         *        배포본은 `_state` 가 그 게임의 사용자 데이터 폴더 쪽이라(`ProcessRoots::findInstalledDataFolder`) 읽기 전용 설치(Program Files)에서도 쓸 수 있다.
         * @details 쓰기 자리는 ProcessRoots 한 곳이 정한다. 세션은 프로세스 것이고 기록은 절대 경로다.
         */
        [[nodiscard]] static AbsolutePath makeRoot( const ProcessRoots& roots );
        /** @brief 잠금 · 기록 핸들을 닫습니다. 폴더는 그대로 둔다 — 다음 회수가 끝난 세션으로 거둔다(테스트가 주인의 끝을 이것으로 흉내 낸다). */
        void close();

    private:
        mutable mutex                      _mutex;
        AbsolutePath                       _folder;
        string                             _id;
        vector<AbsolutePath> _listOpenTemp SW_GUARDED_BY( _mutex ); ///< 기록에 `+` 로 적고 아직 끝나지 않은 임시
        uint64 _tempSerial                 SW_GUARDED_BY( _mutex ); ///< 같은 대상을 여러 스레드가 함께 써도 임시가 겹치지 않게 하는 번호
        NativeFileHandle                   _lockHandle;             ///< `PlatformFileUtil::createExclusiveFile` 의 핸들
        NativeFileHandle _journalHandle    SW_GUARDED_BY( _mutex ); ///< 기록 파일 핸들
    };
} // namespace sw
