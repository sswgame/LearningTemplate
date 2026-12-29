/**
 * @file EditorAssetFileCommands.h
 * @brief 콘텐츠 브라우저의 에셋 파일 관리입니다. 새 폴더와 새 에셋, 이름 바꾸기와 옮기기(참조 고침), 복제, 임포트, 휴지통 삭제, 탐색기에서 보기를 맡습니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/EditorAssetMove.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct DevCommandFailure;
} // namespace sw

namespace sw::editor
{
    class EditorAssetIndex;

    struct EditorNewAssetTemplate;
    struct EditorOpenDocument;

    /** @brief 에셋 지우기(`EditorAssetFileCommands::deleteAsset`)가 파일을 어디로 보낼지입니다. */
    ENUM()
    enum class AssetDeleteMode : uint8
    {
        RecycleBin, ///< OS 휴지통으로 보낸다(되살릴 수 있다). 휴지통이 없는 플랫폼은 지운다
        Permanent,  ///< 바로 지운다
    };

    /**
     * @struct EditorAssetFileCommands
     * @brief 에셋 파일을 만들고 옮기고 지웁니다. 이름은 에셋 이름 규칙(소문자, 숫자, `_`, `-`, `.`)을 지키고, 겹치면 `_2` · `_3` 을 붙입니다.
     * @details 옮기기와 이름 바꾸기는 참조 역색인(`EditorAssetIndex`)이 아는 텍스트 에셋의 글을 새 에셋 id 로 고칩니다(언리얼 Fix Up Redirectors 를 바로 하는 것과 같다).
     *          참조 칸은 아직 경로로 가리키므로 고치는 자리는 경로 칸(`AssetReferenceFields` —
     *          커밋 전 검사 · `py -3 -m Scripts move-asset` 과 같은 `Config/Dev/AssetReferenceFields.json`)의 값이다.
     *          정체성(GUID — `AssetDatabase.h`)의 짝을 지킨다: 옮기기 · 이름 바꾸기 · 휴지통 · 지우기는 원본 곁 `.meta` 를 함께 다루고, 새로 만들기 · 복제 · 가져오기는 새 GUID 를,
     *          내용 바꾸기(`replaceAssetContent`)는 옛 GUID 를 지킨다.
     */
    struct EditorAssetFileCommands
    {
        /** @brief 에셋 이름 규칙에 맞는 이름이면 true 입니다(비어 있지 않고 `[a-z0-9_.-]` 만, `.` 로 시작하지 않는다). */
        static bool isValidAssetName( string_view name );
        /** @brief 파일 이름을 줄기와 붙은 확장자로 나눕니다. 확장자는 첫 `.` 부터입니다(`a.scene.xml` → `a`, `.scene.xml`). */
        static void splitAssetName( string_view fileName, string& outStem, string& outSuffix );
        /** @brief 에셋 id 가 가리키는 있는 파일 · 폴더의 자리입니다 — 옮기기 · 지우기 · 복제 · 가져오기의 대상(내용을 쓰는 자리는 `AssetWriter` 다). 없으면 빈 값입니다. */
        [[nodiscard]] static optional<AbsolutePath> findOperationPath( string_view assetID );
        /** @brief 에셋 id 의 새 자리입니다(옮길 곳 · 가져올 폴더 — 아직 없어도 된다). 풀지 못하면 빈 값입니다. */
        [[nodiscard]] static optional<AbsolutePath> makeOperationPath( string_view assetID );
        /** @brief @p folderAbs 안에 `<stem><suffix>`(있으면 `<stem>_2<suffix>` 부터)를 만들어 자리를 잡고 그 경로를 돌려줍니다(`FileUtil::reserveUniquePath`, 접미사가 비면 폴더). 못 잡으면 빈 글입니다. */
        static AbsolutePath makeUniquePath( const AbsolutePath& folderAbs, string_view stem, string_view suffix );
        /**
         * @brief 글 안의 @p oldID 를 @p newID 로 바꿉니다. 경로 글자(`[a-z0-9_./-]`)가 바로 앞뒤에 붙은 곳은 바꾸지 않습니다(`a.material` 이 `aa.material` 안에서 바뀌지 않게).
         * @return 바꾼 수입니다. 대소문자는 가리지 않고 찾는다.
         */
        static uint32 replaceReference( string& inoutText, string_view oldID, string_view newID );

        /** @brief @p parentAbs 안에 `new_folder` 폴더를 만듭니다. @p parentAbs 가 비었으면(고른 폴더 없음) 알리지 않고 false 입니다. */
        [[nodiscard]] static bool createFolder( const AbsolutePath& parentAbs, AbsolutePath& outFolderAbs );
        /**
         * @brief @p folderAbs 안에 @p assetTemplate(종류 등록의 틀, `EditorAssetTypeRegistry::collectNewAssetTemplates`)의 새 에셋(`<줄기><확장자>`, 겹치면 `_2` 부터)을 씁니다.
         *        @p folderAbs 가 비었으면(고른 폴더 없음) 알리지 않고 false 입니다.
         */
        [[nodiscard]] static bool createAsset( const AbsolutePath& folderAbs, const EditorNewAssetTemplate& assetTemplate, AbsolutePath& outAssetAbs );
        /** @brief 에셋을 같은 폴더에 `<stem>_2` 처럼 복제합니다. 복제본은 새 GUID 를 받는다(원본의 `.meta` 는 베끼지 않는다). */
        [[nodiscard]] static bool duplicateAsset( const AbsolutePath& sourceAbs, AbsolutePath& outAssetAbs );
        /**
         * @brief 에셋을 @p destinationAbs 로 옮기고(이름 바꾸기 포함) 그 에셋을 적은 텍스트 에셋의 경로 칸을 고칩니다(칸 목록을 읽지 못하면 옮기지 않는다).
         * @param inoutIndex 다 만들어진 역색인. 옮긴 파일과 고친 파일의 줄을 다시 훑는다.
         * @param outFixedFileCount 글을 고친 파일 수
         * @return 대상이 이미 있거나, 이름이 규칙에 맞지 않거나, 역색인이 아직이면 아무것도 하지 않고 false 입니다(이유를 알린다).
         */
        [[nodiscard]] static bool moveAsset( const AbsolutePath& sourceAbs, const AbsolutePath& destinationAbs, EditorAssetIndex& inoutIndex, uint32& outFixedFileCount );
        /**
         * @brief 옮기기 묶음을 디스크를 건드리지 않고 계획합니다 — 이름 규칙 · 겹침 · 역색인 · 경로 칸 목록을 확인하고, 고칠 참조 파일과 고칠 수 없는 참조(칸 밖)를 모은다.
         * @return 그대로 적용할 수 있으면 true. false 면 `_failure` 에 이유가 있다(고칠 수 없는 참조가 하나라도 있으면 false — 반쯤 고친 상태를 만들지 않는다).
         */
        [[nodiscard]] static bool planAssetMoves( const vector<EditorAssetMove>& listMove, const EditorAssetIndex& index, EditorAssetMovePlan& outPlan );
        /**
         * @brief 지금 열린 문서를 모읍니다 — 에셋 파일을 연 문서 패널(`IEditorPanelSubsystem::collectOpenDocuments`)과 소스 파일이 있는 활성 씬(미저장은 `EditorWorkspaceSubsystem::isSceneUnsaved`).
         * @details 패널 서비스가 없는 호스트(셸 없는 테스트)는 연 패널이 없다 — 씬만 본다.
         */
        static void collectOpenDocuments( vector<EditorOpenDocument>& outList );
        /**
         * @brief 미저장 문서 중 옮기는 에셋을 적은 참조 파일(@p plan 의 `_listReferrerID` · `_listUnfixedReferrer`)이 있으면 그 id 입니다.
         * @details 옮기기는 디스크의 참조 글을 고친다. 메모리의 미저장 문서는 옛 id 를 들고 있어 다음 저장이 고친 글을 덮는다 — 계획에서 "먼저 저장" 으로 거절한다(감사 P0-4).
         *          디스크에 아직 없는 새 참조는 문서의 미저장 글(`EditorOpenDocument::_unsavedText`)에서 찾는다 — 놓치면 다음 저장이 사라진 옛 경로를 적는다.
         *          언리얼은 로드된 참조자를 메모리에서 고치고 dirty 로 표시한다. 이 엔진은 문서마다 메모리 꼴이 달라 고칠 수단이 없으니 거절이 그 자리다.
         */
        [[nodiscard]] static optional<string> findDirtyReferrerDocument( const EditorAssetMovePlan& plan, const vector<EditorOpenDocument>& listOpen );
        /** @brief 지우려는 에셋 id(파일, 또는 폴더면 그 아래 전부)에 열린 문서가 있으면 그 문서 id 입니다 — 연 문서를 지우면 다음 저장이 파일을 되살린다(감사 P0-4). */
        [[nodiscard]] static optional<string> findOpenDocumentAtOrUnder( string_view deletedID, const vector<EditorOpenDocument>& listOpen );
        /**
         * @brief 옮기기 묶음을 트랜잭션으로 적용합니다. 계획을 다시 세우고, 고칠 글을 모두 미리 만든 뒤 파일을 옮기고 글을 쓴다.
         * @details 옮기기나 쓰기가 하나라도 지면(잠긴 파일 · 읽기 전용) 쓴 글을 원래대로, 옮긴 파일을 거꾸로 되돌린다. 되돌리지 못한 파일은 이름을 오류 로그와 알림에 남긴다.
         *          GUID 로 적은 참조(저장소 안 · 세이브 · 배포된 팩)는 옮겨도 그대로다 — 리다이렉트를 남기지 않는다(유니티 · Godot). 경로 글로 적은 참조만 같은 트랜잭션에서 고친다.
         * @return 다 옮기고 고쳤으면 true(`_fixedFileCount`). false 면 디스크는 시작 상태이거나, 아니면 남은 목록이 로그에 있다.
         */
        [[nodiscard]] static bool applyAssetMoves( const vector<EditorAssetMove>& listMove, EditorAssetIndex& inoutIndex, EditorAssetMovePlan& outPlan );
        /**
         * @brief 폴더 @p sourceFolderAbs 를 @p destinationParentAbs 아래로 옮기는 파일 옮기기 목록을 만듭니다(폴더 안 모든 파일, 하위 폴더 구조 그대로).
         * @return 옮기기 목록입니다. 폴더가 아니거나 · 자기 안으로 옮기기 · 이미 있는 대상 · 빈 폴더면 그 이유입니다. 옮긴 뒤 빈 원본 폴더 지우기는 부른 쪽이 한다.
         */
        [[nodiscard]] static expected<vector<EditorAssetMove>> collectFolderMoves( const AbsolutePath& sourceFolderAbs, const AbsolutePath& destinationParentAbs );
        /**
         * @brief 에셋과 곁의 `.meta` 를 지웁니다. @p mode 가 `RecycleBin` 이면 둘을 한 번에 OS 휴지통으로 보내고, 휴지통이 없는 플랫폼은 그냥 지운다.
         * @details 그 자리(폴더면 그 아래)에 열린 문서가 있으면 지우지 않고 false 입니다(이유를 알린다). 영구 지우기는 에셋이 지워진 뒤에만 `.meta` 를 지운다.
         *          언리얼 `ObjectTools::DeleteAssets` 처럼 지우기 입구는 하나이고 휴지통 여부는 인자다.
         */
        [[nodiscard]] static bool deleteAsset( const AbsolutePath& absolutePath, AssetDeleteMode mode );
        /**
         * @brief 에셋 @p targetAbs 의 내용을 파일 @p newContentAbs 의 것으로 바꾸고 GUID 는 지킵니다(`AssetIdentityRules::replaceContentKeepingIdentity`) — 지우고 다시 만들면 새 GUID 가 된다.
         * @return 콘텐츠 트리 밖이거나 대상에 정체성이 없거나 쓰기가 지면 오류를 남기고 false 입니다(디스크는 시작 상태).
         */
        [[nodiscard]] static bool replaceAssetContent( const AbsolutePath& targetAbs, const AbsolutePath& newContentAbs );
        /**
         * @brief 파일을 Content Browser 폴더로 복사하고 새 GUID 를 줍니다. 같은 이름이 있으면 덮지 않고 `_2` 처럼 새 이름으로 둡니다.
         * @return 복사한 파일 수입니다. 이미 그 폴더에 있는 파일과 없는 파일은 건너뜁니다.
         */
        static uint32 importFiles( const AbsolutePath& destinationFolderAbs, const vector<AbsolutePath>& listSourcePath );
        /**
         * @brief 콘솔 명령의 원본 파일 인자를 읽습니다 - 절대 경로면 그 디스크 파일, 아니면 에셋(`guid:` 참조나 에셋 id `dev/engine/automation/engine/…` — `DevCommandRegistrySubsystem::readAssetArgument`)의 파일이다. 둘 중 무엇인지는 글의 모양(엄격한 절대 경로인지)이 정한다.
         * @details 예전에는 에셋으로 찾아보고 없으면 작업 폴더 상대 경로로 다시 풀었다(같은 글이 작업 폴더에 따라 다른 파일). `scene.open` · `asset.import` 가 같은 입구로 읽는다.
         * @return 그 파일의 절대 경로, 없거나 읽지 못하면 까닭을 담은 실패입니다.
         */
        [[nodiscard]] static expected<AbsolutePath, DevCommandFailure> readSourceFileArgument( const string& argument );

        /**
         * @brief 파일 탐색기에서 이 경로를 선택한 채로 엽니다.
         * @details 셸 없이 열도록 `Process::showInFileManager` 로 부른다. 셸(`system`)을 거치면 경로 안의 `&` 와 `"` 가 명령으로 해석되고 콘솔 창이
         *          한 번 깜빡인다.
         */
        static bool showInFileExplorer( string_view absolutePath );
        /** @brief `showInFileExplorer` 가 실행할 명령줄입니다(경로가 비면 빈 문자열). 실행 없이 인자를 단언할 수 있게 따로 둔다. */
        [[nodiscard]] static string makeFileExplorerCommand( string_view absolutePath );
    };
} // namespace sw::editor
