/**
 * @file EditorAutosaveSubsystem.h
 * @brief 씬 자동 저장과 비정상 종료 뒤 복구입니다(ImGui 없음). 원본을 덮지 않는 세대별 사본을 에디터 상태 폴더에 두고, 다음 기동에서 복구를 묻는다.
 * @details 언리얼 Auto Save(`Autosaves` 의 사본 · 다음 기동의 Restore 대화상자) · 유니티의 `Temp/__Backupscenes` 와 같은 자리다.
 *          - 쓰는 곳: `<에디터 상태 폴더>/Autosave/<파일 세션 id>/<씬 칸>/<세대>.scene.xml` 과 옆의 `<세대>.meta`(프로젝트 · 원본 id · 원본 수정 시각 · 저장 시각).
 *            세션(에디터 프로세스 하나)마다 폴더 하나와 주인 기록 `session.owner`(그 폴더를 쥔 파일 세션 id)다 — 두 에디터가 서로의 사본을 지우지 않는다(유니티 프로세스별 `Temp/__Backupscenes`).
 *          - 쓰는 때: 씬이 dirty 이고 지난 사본 뒤 편집이 있었고 주기(환경설정 Editor/Autosave)가 지났을 때. Play 중에는 쓰지 않는다. 원본이 없는 새 씬은 `untitled-<씬 세대>` 칸에 쓰고, 복원하면 소스 없는 새 씬으로 열린다(저장은 다른 이름 저장).
 *          - 정리: 그 씬을 정상 저장하면 그 씬의 사본을, 편집기를 끝내면 자기 세션 폴더(넘겨받은 것 포함)를 지운다. 세대는 환경설정 수만 남긴다.
 *            세션 id 는 프로세스의 파일 세션 id(`FileSession::getID`)라 모듈 리로드 · 백엔드 교체 뒤에도 같은 폴더에 이어 쓴다 — 리로드는 가장 죽기 쉬운 순간이라 사본을 지우지 않는다.
 *          - 비정상 종료: 세션은 쥔 폴더를 제 파일 세션 폴더의 기록(`EditorAutosaveSession::kRecordFileName`)에 적어 둔다. 기동 때 주인 파일 세션이 끝난 기록만
 *            지난 세션이 끝나지 않은 것이다 — 그 세션의 OS 잠금을 쥔 채(`FileSession::recoverAbandoned`) 이 세션이 넘겨받고(주인 기록을 고쳐 쓴다) 남은 사본을 복구 후보로 둔다.
 *            잠금을 잡은 에디터 하나만 넘겨받아, 동시에 기동한 두 에디터가 같은 사본을 함께 넘겨받지 않는다. pid 는 다시 쓰여 이 판정에 쓰지 않는다.
 *          - 복구: 다른 프로젝트의 사본, 사본 뒤에 바뀐 원본에는 적용하지 않는다(이유를 보인다). 복원은 사본을 열고 소스를 원래 id 로 돌린 뒤 씬을 dirty 로 둔다 —
 *            원본은 사용자가 저장할 때만 바뀌고, 되돌리기 기록은 새 씬과 같이 빈 채로 시작한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathKey.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FileWriteTarget;
} // namespace sw

namespace sw::editor
{
    struct EditorDocumentAutosaveEntry;

    /**
     * @struct EditorAutosaveMeta
     * @brief 사본 옆 메타(`key=value` 줄)입니다. 씬 사본과 문서 사본이 같은 칸과 같은 복원 거절 규칙을 쓴다.
     */
    struct EditorAutosaveMeta
    {
        static constexpr const utf8* kFileSuffix = ".meta"; ///< 사본 이름에 붙이는 메타 파일 접미사

        string _sourceReference;        ///< 원본의 참조 글(`AssetIndex::makeIndexedReferenceText`). 새 씬은 비어 있다
        string _panelID;                ///< 사본을 낸 상태 문서 패널. 에셋 문서 · 씬은 비어 있다
        string _projectRoot;            ///< 사본을 쓴 프로젝트 루트
        uint64 _sourceContentHash{ 0 }; ///< 그때 원본 파일의 내용 해시(`ContentHash`). 0 은 원본이 아직 없었다(새 문서 · 새 씬)
        int64  _savedTicks{ 0 };        ///< 사본을 쓴 시각(`FileUtil::getCurrentFileWriteTime` 눈금)

        /** @brief 메타 글입니다. */
        [[nodiscard]] string makeText() const;
        /** @brief 메타 글 @p metaText 를 읽습니다. 없는 칸은 빈 글 · 0 입니다. */
        [[nodiscard]] static EditorAutosaveMeta read( string_view metaText );
        /**
         * @brief 복원 거절 이유입니다(비면 복원할 수 있다). 다른 프로젝트, 풀리지 않거나 사라진 원본, 읽지 못한 원본, 사본 뒤에 바뀐 원본을 거절한다.
         * @param what 원본 종류(`scene` · `document`)로 이유 글에 들어간다.
         * @param currentHash 지금 원본의 내용 해시입니다. 원본이 없으면 0 이다.
         */
        [[nodiscard]] string findRefusal( const ComparableDiskPath& projectKey, string_view what, bool bSourceResolved, const expected<uint64>& currentHash ) const;
    };

    /** @brief 세션을 내리는 까닭입니다. 편집기 종료만 폴더를 지운다. */
    ENUM()
    enum class EditorAutosaveSessionEnd : uint8
    {
        ModuleReload, ///< 모듈 리로드 · 백엔드 교체 — 같은 프로세스의 다음 인스턴스가 이어 쓴다
        EditorExit,   ///< 편집기 종료(호스트가 `requestBackgroundStop` 으로 알렸다)
    };

    /**
     * @struct EditorAutosaveSession
     * @brief 자동 저장 세션 하나(에디터 프로세스의 파일 세션 id)와 그 폴더의 디스크 규칙입니다. 폴더 이름은 세션 id 다(뜻을 읽지 않는다 — 주인은 주인 기록이 말한다).
     * @details 씬 · 에디터 상태 없이 루트 폴더만 받는다 — 단위 테스트가 스크래치 폴더와 스크래치 파일 세션으로 부른다.
     */
    REFLECT( DevReflect )
    struct EditorAutosaveSession
    {
        REFLECT_BODY( DevReflect );
        /** @brief 세션 폴더 안의 주인 기록 파일 이름입니다(`session=<파일 세션 id>` 한 줄). */
        static constexpr const utf8* kOwnerFileName = "session.owner";
        /** @brief 파일 세션 폴더 안의 기록 이름입니다 — 이 세션이 쥔 자동 저장 폴더(한 줄에 하나). 주인 프로세스가 끝나면 다음 에디터가 이 기록으로 넘겨받는다. */
        static constexpr const utf8* kRecordFileName = "Autosave";

        string _sessionID; ///< 세션을 연 에디터 프로세스의 파일 세션 id(`FileSession::getID`)

        /** @brief 이 세션의 폴더 `<root>/<세션 id>` 입니다. */
        AbsolutePath makeFolder( const AbsolutePath& root ) const;
        /**
         * @brief 이 세션을 엽니다 — 자기 폴더 · 주인 기록과 파일 세션 기록(@p sessionsRoot 아래)을 쓰고, 주인이 끝난 파일 세션의 기록에 적힌 @p root 아래 폴더를 넘겨받는다
         *        (주인을 이 세션으로 고쳐 쓴다). 넘겨받기는 그 세션의 잠금을 쥔 채 한다 — 잠금을 잡지 못한 쪽(동시에 기동한 다른 에디터)은 넘겨받지 않는다.
         *        주인 기록이 그 끝난 세션이거나 없는(열다 · 지우다 끊긴) 폴더만 넘겨받는다. 끝난 기록에 남은 옛 줄이 이미 다른 세션에 넘어간 폴더를 가리켜도 건드리지 않는다.
         * @param outListRecoveredFolder 넘겨받은 폴더(앞서 이 세션이 넘겨받은 것 포함 — 리로드 뒤에도 복구 후보를 다시 보인다). 살아 있는 다른 세션은 넣지 않는다.
         * @return 자기 폴더 · 주인 기록 · 파일 세션 기록을 쓰지 못했거나 끝난 세션의 기록을 지우거나 고쳐 쓰지 못하면 false 입니다.
         */
        [[nodiscard]] bool open( const AbsolutePath& root, const AbsolutePath& sessionsRoot, vector<AbsolutePath>& outListRecoveredFolder ) const;
        /** @brief 편집기 종료입니다 — 주인이 이 세션인 폴더(자기 것 + 넘겨받은 것)와 파일 세션 기록(@p sessionsRoot 아래)을 지운다. 다른 에디터의 폴더는 그대로다.
         *  폴더를 하나라도 못 지우면 기록을 남겨 다음 기동이 넘겨받는다.
         *  `open` 이 끝나지 않은 세션(자기 폴더의 주인 기록이 없다)은 아무것도 지우지 않는다 — 넘겨받은 폴더를 다음 기동이 다시 넘겨받는다. */
        void removeOwned( const AbsolutePath& root, const AbsolutePath& sessionsRoot ) const;

    private:
        /** @brief 세션 폴더 @p sessionFolder 의 주인 파일 세션 id 를 읽습니다. 없거나 비었으면 false 입니다(세션 폴더가 아니다). */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool readOwner( const AbsolutePath& sessionFolder, string& outSessionID );
    };

    /**
     * @class EditorAutosaveSubsystem
     * @brief 자동 저장과 복구입니다. 복구 후보 · 이 세션의 폴더 · 복원 청을 들고 그 일을 멤버로 한다(언리얼 `FPackageAutoSaver` 를 `UUnrealEdEngine` 이 드는 자리).
     * @details 정적 함수는 상태를 쓰지 않는 것뿐이다: 이 서브시스템이 내려간 뒤에 부르는 `endSession` 과, 칸 이름 · 원본 해시처럼 인자만 보는 규칙.
     */
    REFLECT( DevReflect )
    class EditorAutosaveSubsystem final : public EditorSubsystem
    {
    public:
        /** @brief 복구 후보 하나(씬 하나의 가장 새 사본)입니다. */
        struct Entry
        {
            AbsolutePath _snapshotAbs;            ///< 가장 새 사본의 디스크 경로
            string       _snapshotID;             ///< 그 사본의 에셋 id(`autosave/…` — 붙인 도메인)
            string       _sourceID;               ///< 원래 씬의 에셋 id(훑은 때의 자리). 비면 저장한 적 없는 새 씬이다
            string       _sourceReference;        ///< 메타에 적힌 원래 씬의 참조 글(GUID 참조) — 훑은 뒤 씬을 옮겨도 복원이 지금 자리를 찾는다
            string       _projectRoot;            ///< 사본을 쓴 프로젝트 루트
            int64        _savedTicks{ 0 };        ///< 사본을 쓴 시각(`FileUtil::getCurrentFileWriteTime` 눈금)
            uint64       _sourceContentHash{ 0 }; ///< 그때 원본 파일의 내용 해시(`ContentHash`). 0 은 메타에 없음 — 바뀐 원본으로 거절한다
            uint32       _generationCount{ 0 };   ///< 남은 세대 수
            string       _refusal;                ///< 복원할 수 없는 이유(비면 복원할 수 있다)
        };

        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "EditorAutosaveSubsystem", MemoryTag::Editor );
        EditorAutosaveSubsystem();
        ~EditorAutosaveSubsystem() override;
        EditorAutosaveSubsystem( const EditorAutosaveSubsystem& )            = delete;
        EditorAutosaveSubsystem& operator=( const EditorAutosaveSubsystem& ) = delete;

        void resetToFreshEditor() override;
        /** @brief 세션을 내립니다 — 도메인을 떼고, 편집기 종료일 때만 자기 세션 폴더를 지운다. 에디터 데이터가 내려가기 직전에 부른다(이 서브시스템은 이미 없다 — 주인 기록의 파일 세션 id 로 자기 폴더를 찾는다). */
        static void endSession( EditorAutosaveSessionEnd reason );

        /** @brief 게임 단계가 프레임마다 부릅니다 — 첫 프레임에 세션을 열고(잠금 · 복구 후보), 복원이 끝난 씬의 소스를 돌리고, 요청된 복원을 열고, 주기가 되면 사본을 쓴다. */
        void update();
        /** @brief 지금 씬의 사본을 바로 씁니다(주기 무시 — 개발 명령 `autosave.now`). 썼으면 true 입니다. */
        bool writeSnapshotNow();
        /** @brief 지금 사본 폴더를 복구 후보로 다시 읽습니다(개발 명령 `autosave.rescan` — 비정상 종료 시나리오). 후보 수입니다. */
        uint32 refreshRecoverable();
        /** @brief 씬 @p sourceID 를 정상 저장했습니다 — 그 씬의 사본을 지운다(남겨 두면 다음 기동이 이미 저장한 일을 복구하라고 묻는다). */
        void onSceneSaved( string_view sourceID );
        /**
         * @brief UI 쪽 — 후보 @p index 의 복원을 요청합니다. 실행은 게임 단계(`update`)가 한다: 씬 열기 입구(`tryOpenScene`: Play 중 거절 · 미저장 확인)로 사본을 열고,
         *        열리면 소스를 원래 id 로 돌리고 dirty 로 두고 후보에서 뺀다. 확인에서 취소하면 후보는 남는다. 거절 이유는 그때 알린다.
         * @details 요청은 번호가 아니라 사본 id 로 붙잡는다 — 실행 전에 다른 줄을 지우면 번호가 당겨진다. 번호가 범위 밖이면 false 입니다.
         */
        bool requestRestore( uint32 index );
        /**
         * @brief 사본 id 가 @p snapshotID 인 후보의 사본 폴더를 지웁니다. 없으면(그 사이 지웠거나 복원했다) 아무것도 지우지 않고 false 입니다.
         * @details 번호로 짚지 않는다. 줄을 그린 뒤 자동 저장 · 다시 훑기가 목록을 바꾸면 번호는 다른 사본을 가리킨다.
         */
        bool discard( string_view snapshotID );
        /**
         * @brief 문서 후보 @p index 를 복원합니다 — 문서를 에셋 포커스로 열게 하고(상태 문서는 그 패널을 연다), 그 문서 패널이 읽으면(`takePendingDocumentRestore`) 사본 글을 되돌리기와 같은 길로 적용해 dirty 로 둔다.
         * @details 거절 이유가 있거나 사본 글을 읽지 못하면 false 입니다. 다른 문서를 고치고 있었으면 미저장 확인은 문서 열기 길이 한다.
         */
        bool restoreDocument( uint32 index );
        /** @brief 문서 @p documentPath(에셋 id 또는 상태 문서의 파일 id)에 사본 글 @p text 를 적용하라고 청합니다. 그 문서를 든 패널이 꺼낸다(`takePendingDocumentRestore` · `peekPendingDocumentRestore`). 앞 청은 버린다. */
        void requestDocumentRestore( string documentPath, string text );
        /** @brief 사본 파일이 @p copyPath 인 문서 후보의 사본을 지웁니다. 없으면 false 입니다(`discard` 와 같은 까닭으로 번호로 짚지 않는다). */
        bool discardDocument( string_view copyPath );
        /** @brief 문서 패널이 @p documentPath 를 읽은 직후 부릅니다 — 그 문서의 복원 청이 있으면 사본 글을 @p outText 에 꺼내고 true 입니다(청과 사본은 지운다). */
        [[nodiscard]] bool takePendingDocumentRestore( string_view documentPath, string& outText );
        /**
         * @brief 복원을 청한 문서와 사본 글을 꺼내지 않고 봅니다. 청이 없으면 false 입니다. 상태 문서 패널이 자기 파일인지 보고 적용한 뒤 `takePendingDocumentRestore` 로 꺼낸다.
         * @details 두 글은 청이 남아 있는 동안만 유효하다.
         */
        [[nodiscard]] bool peekPendingDocumentRestore( string_view& outDocumentPath, string_view& outText ) const;
        /** @brief 복원 청을 거둡니다(사본 · 후보는 남는다). 사본 글을 적용하지 못한 패널이 부른다. */
        void cancelPendingDocumentRestore();

        /** @brief 복구 후보입니다. 지난 세션이 비정상 종료했을 때만 찬다. */
        const vector<Entry>& getRecoverable() const;
        /** @brief 문서 패널의 복구 후보입니다(감사 E-1). 씬 후보와 같이 지난 세션이 비정상 종료했을 때(또는 `autosave.rescan`)만 찬다. */
        const vector<EditorDocumentAutosaveEntry>& getRecoverableDocuments() const;
        /** @brief 이 세션의 사본 폴더입니다. 세션을 아직 열지 않았거나 열지 못했으면 빈 경로입니다 — 문서 사본(`EditorDocumentAutosaveEntry`)도 이 안에 쓴다. */
        const AbsolutePath& getSessionFolder() const;
        /** @brief 이 세션에 쓴 씬 사본 수입니다. */
        uint32 getWrittenCount() const;
        /** @brief 이 세션에 복원한 씬 사본 수입니다. */
        uint32 getRestoredCount() const;
        /** @brief 이 세션에 복원한 문서 사본 수입니다. */
        uint32 getRestoredDocumentCount() const;

        /** @brief @p listEntry 에서 사본 id(`normalizeAssetID` 로 견준다)가 @p snapshotID 인 후보의 번호를 찾습니다. 없으면 false 입니다(그 사이 지웠거나 복원했다). */
        [[nodiscard]] static bool tryGetRecoverableIndex( const vector<Entry>& listEntry, string_view snapshotID, uint32& outIndex );
        /** @brief 씬 · 문서의 에셋 id 를 사본 폴더 이름(`[a-z0-9_.-]`)으로 바꿉니다. 정체성(GUID)이 있으면 그 이름이라 옮겨도 같고, 없으면 id 의 이름입니다. */
        static string makeSlotName( string_view sourceID );
        /**
         * @brief 에셋 id @p sourceID 의 원본 파일 내용 해시입니다. 풀지 못하거나 아직 없으면(새 문서) 0 입니다 — 사본을 쓸 때와 복구할 때 같은 규칙으로 견준다.
         * @return 있는 파일을 읽지 못하면 오류입니다. 0 으로 접으면 기록이 0 인 사본(새 문서)이 그 원본 위에 복원된다.
         */
        [[nodiscard]] static expected<uint64> computeSourceHash( string_view sourceID );
        /** @brief 문서 사본 @p entry 가 가리키는 원본의 내용 해시입니다 — 에셋 문서는 `computeSourceHash`, 상태 문서는 저장할 파일(`EditorDocumentAutosaveEntry::resolveFileID`). 규칙은 `computeSourceHash` 와 같다. */
        [[nodiscard]] static expected<uint64> computeDocumentSourceHash( const EditorDocumentAutosaveEntry& entry );

    private:
        /**
         * @brief @p target 이 자동 저장 뿌리 @p autosaveRoot 의 세션 폴더 안쪽(`<root>/<세션>/…`)이면 true 입니다. 지우기 전에 대상이 사본 자리인지 본다.
         * @details 판정한 그 값을 `FileUtil::removeFile` · `removeFolder` 에 넘긴다. 판정 뒤 링크를 바꿔도 지우기는 판정 때 연 폴더에서 일어난다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isInsideSessionFolder( const AbsolutePath& autosaveRoot, const FileWriteTarget& target );
        /**
         * @brief 세션을 엽니다 — 자기 폴더 · 주인 기록을 쓰고, 주인 파일 세션이 끝난 폴더를 넘겨받아 복구 후보로 모으고, 사본 루트를 도메인으로 붙인다.
         * @details 주인이 끝난 세션만 비정상 종료다. 살아 있는 다른 에디터의 폴더는 보지 않는다. 세션 id 는 프로세스의 파일 세션 id(`FileSession::getID`)라
         *          모듈 리로드 · 백엔드 교체로 다시 선 인스턴스는 같은 폴더를 잇고, 그 폴더는 복구가 아니다.
         */
        void beginSession();
        /** @brief 지금 씬의 사본 하나를 씁니다. 원본이 없는 새 씬은 `untitled-<세대>` 칸에 쓴다. Play 중 · 저장이 막혔으면 쓰지 않는다. */
        bool writeSnapshot();
        /**
         * @brief 씬이 바뀐 뒤 그것이 복원을 청한 사본이면 소스를 원래 id 로 돌리고 dirty 로 두고 후보에서 뺀다(원본은 사용자가 저장할 때만 바뀐다).
         * @details 복원은 `tryOpenScene` 을 거쳐 미저장 확인 뒤로 미뤄질 수 있다 — 취소하거나 다른 씬이 열리면 활성 씬이 사본이 아니니 소스를 건드리지 않고 청을 버린다.
         */
        void finishPendingRestore();
        /** @brief 게임 단계 — UI 가 요청한 복원을 엽니다. 그 사이 후보가 지워졌으면 알리고 버린다. */
        void runRequestedRestore();
        /**
         * @brief 후보 @p index 를 엽니다(게임 단계, `requestRestore` 가 남긴 요청). 씬 열기와 같은 입구라 Play 중이면 거절하고, 지금 씬이 dirty 면 미저장 확인 뒤로 미룬다.
         *        후보는 사본이 실제로 열린 뒤 뺀다(`finishPendingRestore`). 거절 · Play 중이면 false 입니다.
         */
        bool restoreEntry( uint32 index );

    private:
        struct State;
        unique_ptr<State> _pState; ///< 몸통이 문서 사본 형식을 써 .cpp 에 둔다
    };
} // namespace sw::editor
