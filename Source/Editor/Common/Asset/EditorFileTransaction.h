/**
 * @file EditorFileTransaction.h
 * @brief 여러 파일을 바꾸는 에디터 연산(에셋 옮기기 · 임포트 산출물 교체 · 현지화 표 저장)을 디스크 저널로 묶어, 도중에 지거나 프로세스가 죽어도 시작 전 상태로 되돌립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    class AssetWriter;
    enum class AssetWriteResult : uint8; // AssetWriter.h — 값으로만 넘겨 헤더를 끌어오지 않는다

    /**
     * @class EditorFileTransaction
     * @brief 되돌리기 기록(undo log)을 먼저 적고 파일을 바꾸는 트랜잭션입니다. 끝나지 않은 저널은 다음 기동이 되돌립니다(`recoverAbandoned`).
     * @details 단계마다 저널 한 줄을 덧붙인 뒤 디스크를 바꾼다(시작 기록 → 단계 → 끝 기록). 되돌리기에 쓸 원본은 저널 폴더의 백업 파일이고, 단계의 되돌리기는
     *          디스크 상태만 보고 판정해 몇 번 다시 해도 같다. 끝 기록은 저널 파일을 지우는 것이다(그 순간이 커밋). 그 뒤 백업을 지운다.
     *          언리얼 · 유니티의 에셋 이동은 파일마다 이름 바꾸기이고 중단을 되돌리지 않는다(유니티는 다음 기동의 재임포트가 .meta 를 맞춘다). 이 엔진은 참조 글까지
     *          고치는 여러 파일 연산이라 데이터베이스의 되돌리기 기록 방식을 쓴다. 저널은 쓴 프로세스의 파일 세션 폴더(`FileSession`)에 두고, 그 세션의 주인이 끝났을 때
     *          (OS 잠금을 잡을 수 있을 때)만 되돌린다 — 살아 있는 다른 에디터 · 도구의 트랜잭션은 건드리지 않는다.
     *          전원이 나가도 맞게 둘을 지킨다(쓰기 앞 기록의 규칙): 단계의 줄은 그 단계가 디스크를 바꾸기 전에 저장 장치까지 내리고(`FileUtil::writeFile` 의 `FileWritePlacement::Append` · `FileSyncMode::Durable`),
     *          백업은 원본을 바꾸기 전에 내린다. 저널을 지우기(커밋 · 되돌리기 끝) 전에는 단계가 바꾼 파일과 폴더 항목을 모두 내린다(`FileUtil::flushToStorage`).
     */
    class SW_EDITOR_API EditorFileTransaction final
    {
    public:
        /** @brief 단계 하나입니다(저널 한 줄). */
        ENUM()
        enum class StepKind : uint8
        {
            Move,      ///< `_path` 를 `_target` 으로 옮겼다(`_target` 은 없던 자리)
            Overwrite, ///< `_path` 를 덮어쓰거나 만들었다. 있던 파일이면 `_backup` 이 원본이다
            Remove,    ///< `_path` 를 지웠다. `_backup` 이 원본이다
            Fill       ///< 폴더 `_path` 아래에 이름을 미리 모르는 파일을 만든다. `_listKeep` 의 자취(남의 결과) 밖은 이 트랜잭션이 만든 것이다
        };
        struct Step
        {
            StepKind       _kind{ StepKind::Move };
            AbsolutePath   _path;
            AbsolutePath   _target;   ///< Move 의 대상
            AbsolutePath   _backup;   ///< Overwrite · Remove 의 원본 사본(없던 파일을 만든 Overwrite 는 빈 경로)
            vector<string> _listKeep; ///< Fill 이 건드리지 않는 자취(확장자를 뗀 소문자 경로 — 그 이름의 파일과 그 이름의 폴더 아래)
        };
        /** @brief 트랜잭션을 끝낸 결과입니다(`finish`). */
        ENUM()
        enum class Finish : uint8
        {
            Committed,  ///< 모든 단계가 디스크에 남았다
            RolledBack, ///< 시작 전 상태로 다 되돌렸다
            Incomplete, ///< 되돌리지 못한 파일이 남았다. 경로는 `EditorFileTransaction.RollbackIncomplete` 가 남겼고 저널이 남아 다음 기동이 다시 되돌린다
        };
        /** @brief 결과 경로를 덮는 자취를 어디서 찾았는지입니다(`findFootprintHit`). */
        ENUM()
        enum class FootprintHit : uint8
        {
            None,   ///< 어느 자취의 것도 아니다
            File,   ///< 경로 자신의 자취가 집합에 있다(`<자취>.<확장자>`)
            Folder, ///< 조상 폴더가 자취다(`<자취>/` 아래)
        };

        /** @brief 파일 세션 폴더 안의 저널 폴더 이름입니다. */
        static constexpr const utf8* kJournalFolderName = "FileJournal";

        /**
         * @brief 기본 저널 폴더 `<이 프로세스의 파일 세션 폴더>/FileJournal` 입니다(`FileSession::getDefaultRoot` 는 `<프로젝트>/build/LocalState` 아래라 콘텐츠와 같은 볼륨이고,
         *        백업이 이름 바꾸기로 끝난다).
         */
        [[nodiscard]] static AbsolutePath getDefaultJournalRoot();
        /**
         * @brief 주인이 끝난 파일 세션의 저널을 모두 되돌립니다. 에디터 기동(`AssetHotReloadSubsystem::initialize`)이 색인을 세우기 전에 부른다.
         * @details 되돌리지 못한 저널은 오류 로그를 남기고 그대로 둔다 — 그 세션 폴더가 남아 다음 기동이 다시 한다.
         */
        static void recoverAbandoned();
        /** @brief 저널 파일 하나를 되돌립니다(주인이 끝났는지는 보지 않는다 — `recoverAbandoned` 가 본다). 다 되돌렸으면 저널 · 백업을 지우고 true 입니다. */
        [[nodiscard]] static bool recoverJournal( const AbsolutePath& journalPath );
        /**
         * @brief 결과 경로 @p path 의 자취(`_listKeep` 의 원소, 확장자를 뗀 `PathText::normalizePath` 글)입니다. 결과 파일 `<자취>.<확장자>` 와 옆 폴더 `<자취>/` 가 그 원본의 것이다.
         * @details 저널에 그대로 적히고, 임포터가 같은 자리에 쓰는 원본을 묶을 때(`AssetImportDigestUtil`)도 이 글로 견준다. 만드는 곳은 여기 하나다.
         */
        [[nodiscard]] static string makeFootprint( string_view path );
        /**
         * @brief 결과 경로 @p path 를 덮는 자취를 @p uniqueFootprint(`makeFootprint` 글의 집합)에서 찾습니다. 옆 폴더(`Folder`)를 먼저 본다.
         *        그래서 결과 파일 일치를 일부 종류에만 받는 쪽(모델 임포터의 `.mesh`)도 폴더 안의 파일은 놓치지 않는다.
         * @details 접은 경로를 한 번만 만들고 조상 폴더와 자취는 그 뷰로 찾는다. Fill 되돌리기와 커밋 전 내리기가 폴더의 파일마다 부르는 자리다.
         */
        [[nodiscard]] static FootprintHit findFootprintHit( string_view path, const unordered_set<string>& uniqueFootprint );

        /** @brief @p journalRoot 아래에 저널을 열 준비를 합니다. @p label 은 로그 · 저널 머리에 적는 연산 이름입니다. */
        EditorFileTransaction( const AbsolutePath& journalRoot, string_view label );
        /** @brief 커밋도 되돌리기도 하지 않고 사라지면 저널을 남긴다(중단과 같다 — 다음 기동이 되돌린다). 오류 로그를 남긴다. */
        ~EditorFileTransaction();
        EditorFileTransaction( const EditorFileTransaction& )            = delete;
        EditorFileTransaction& operator=( const EditorFileTransaction& ) = delete;

        /** @brief 저널 파일을 만들고 시작 기록을 적습니다. 실패하면 오류 로그를 남기고 false 이고 아무 단계도 하지 않는다. */
        [[nodiscard]] bool begin();
        /** @brief @p from 을 @p to(없는 자리)로 옮깁니다. 같은 볼륨이면 이름 바꾸기, 아니면 복사 뒤 원본 지우기다. 지면 false 이고 디스크는 그대로다. */
        [[nodiscard]] bool move( const AbsolutePath& from, const AbsolutePath& to );
        /** @brief 곧 @p path 를 덮어쓰거나 만든다고 적고, 있던 파일이면 백업합니다. 쓰기는 부르는 쪽(임포터)이 한다. 쓰기 문 `AssetWriter` 로 쓰는 파일은 `writeFile` 을 쓴다. */
        [[nodiscard]] bool prepareOverwrite( const AbsolutePath& path );
        /**
         * @brief 쓰기 문 @p writer 로 @p path 를 쓰는 단계 하나입니다. 쓰기 문이 열 경로를 백업한 뒤(`prepareOverwrite`) @p write 가 쓴다. @p write 는
         *        `AssetWriteResult()` 함수 객체다(`writer.saveAsset` · `writer.writeText` 를 부른다). 여러 파일을 쓰는 명령(에셋 옮기기의 참조 글 · 현지화 표 · 번역 메모리)이 이 길로 쓴다.
         * @details 되돌리면 그 파일의 기준을 @p writer 에 디스크 내용으로 다시 적는다. 그래야 되돌린 글을 밖에서 바뀐 것으로 보고 다음 저장을 거절하지 않는다.
         *          그래서 @p writer 는 커밋이나 되돌리기가 끝날 때까지 살아 있어야 한다. 쓰기 실패(`Failed`)는 여기서 오류로 남긴다. 거절은 쓰기 문이 이미 알렸다.
         * @return 썼으면 true 입니다. 아니면 부르는 쪽이 `finish( false )` 로 되돌린다.
         */
        template <typename Func>
        [[nodiscard]] bool writeFile( AssetWriter& writer, const DiskPath& path, Func&& write )
        {
            return prepareWrite( writer, path ) && finishWrite( path, write() );
        }
        /**
         * @brief 부르는 쪽이 @p path 를 처음부터 새로 쓴다고 적습니다. 있던 파일은 복사하지 않고 백업 자리로 옮긴다(큰 산출물 · 임포트 결과). 없던 자리면 만든다고 적는다.
         * @details 쓰기 문이 있던 파일을 보는 자리(`AssetWriter` 의 읽기 전용 · 바뀜 확인)에는 `prepareOverwrite` 를 쓴다 — 여기서는 쓰기 전까지 파일이 없다.
         */
        [[nodiscard]] bool setAside( const AbsolutePath& path );
        /**
         * @brief 곧 폴더 @p folder 아래에 이름을 미리 모르는 파일을 만든다고 적습니다(임포터의 옆 폴더). 되돌리기는 @p listKeep 자취 밖의 파일을 모두 지운다.
         * @details 앞 판의 파일은 먼저 `setAside` 로 옮겨 둔다 — 그러면 되돌릴 때 폴더에 남은 것(자취 밖)은 이 트랜잭션이 만든 것이다. 자취는 확장자를 뗀 소문자 경로다
         *          (`<자취>.<확장자>` 파일과 `<자취>/` 아래). 같은 폴더 아래에 결과를 두는 다른 원본의 것을 지키는 데 쓴다.
         */
        [[nodiscard]] bool recordFill( const AbsolutePath& folder, vector<string> listKeep );
        /** @brief @p path 를 백업 자리로 옮겨 지웁니다. 없는 파일이면 할 일이 없고 true 입니다. */
        [[nodiscard]] bool remove( const AbsolutePath& path );
        /**
         * @brief 트랜잭션을 끝냅니다. 단계를 모두 했으면(@p bAllDone) 저널을 지워 커밋하고, 아니면(또는 저널을 지우지 못하면) 되돌린다. 여러 파일을 쓰는 명령은 모두 이것으로 끝낸다.
         * @details 되돌리지 못한 경로는 `rollback` 이 오류 로그 하나에 모아 남긴다. 부르는 쪽은 결과로 제 알림만 고른다.
         */
        [[nodiscard]] Finish finish( bool bAllDone );
        /** @brief `finish( true )` 가 커밋했으면 true 입니다. */
        [[nodiscard]] bool commit() { return finish( true ) == Finish::Committed; }
        /**
         * @brief 한 단계씩 거꾸로 되돌리고 저널 · 백업을 지웁니다. 되돌리지 못한 것이 있으면 그 경로를 오류 로그로 남기고 저널을 남긴다(다음 기동이 다시 한다).
         * @return 되돌리지 못한 경로입니다. 비면 다 되돌렸다.
         */
        vector<string> rollback();

        /** @brief 시작했고 아직 커밋 · 되돌리기를 하지 않았으면 true 입니다. */
        bool isOpen() const { return _bOpen == SW_TRUE; }
        /** @brief 저널 파일 경로입니다(`begin` 전에는 빈 경로). */
        const AbsolutePath& getJournalPath() const { return _journalPath; }
        /** @brief 적은 단계입니다. */
        const vector<Step>& getSteps() const { return _listStep; }

    private:
        /** @brief 단계를 저널에 덧붙이고 목록에 옮겨 넣습니다. 적은 단계는 `_listStep.back()` 이다. */
        [[nodiscard]] bool record( Step step );
        /** @brief 다음 백업 자리입니다(`<저널 이름>/<번호>`). */
        AbsolutePath makeBackupPath() const;
        /** @brief `writeFile` 의 앞 절반입니다. 쓰기 문이 열 경로를 백업하고, 되돌릴 때 기준을 다시 적을 파일로 @p writer 와 함께 기억한다. */
        [[nodiscard]] bool prepareWrite( AssetWriter& writer, const DiskPath& path );
        /** @brief `writeFile` 의 뒤 절반입니다. 쓰기 실패면 오류를 남긴다. 썼으면 true 입니다. */
        [[nodiscard]] static bool finishWrite( const DiskPath& path, AssetWriteResult written );

    private:
        /** @brief 쓰기 문으로 쓴 파일 하나입니다. 되돌릴 때 그 쓰기 문의 기준을 다시 적는다. */
        struct WrittenFile
        {
            AssetWriter* _pWriter{ nullptr };
            DiskPath     _path;
        };

        AbsolutePath           _journalRoot;
        AbsolutePath           _journalPath;
        AbsolutePath           _backupFolder; ///< 번호를 잡은 폴더(`begin` 이 만들고 끝낼 때 저널 다음에 지운다). 저널은 이 이름 + `.journal`
        string                 _label;
        vector<Step>           _listStep;
        unordered_set<string>  _uniqueTouched; ///< 덮어쓸 자리의 `PathText::makeComparableDiskPath` 글(같은 파일을 두 번 백업하지 않는다)
        vector<WrittenFile>    _listWritten;   ///< `writeFile` 로 쓴 파일
        uint8                  _bOpen    : 1;  ///< 저널을 열었고 아직 끝내지 않았다
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw::editor
