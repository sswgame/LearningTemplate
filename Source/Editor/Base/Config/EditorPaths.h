/**
 * @file EditorPaths.h
 * @brief 에디터의 프로젝트 루트, 상태 폴더(State/Editor), 상태 파일 이름을 정의합니다. UI 에 의존하지 않습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    class AssetPaths;
} // namespace sw

namespace sw::editor
{
    class EditorPaths
    {
    public:
        // ------------------------------------------------------------------------------
        // 프로젝트 루트와 에디터 상태 폴더(State/Editor)
        //    Resource 의 부모가 프로젝트 루트다. 상태 폴더는 없으면 만든다. 사람이 쓰는 설정(Config/Editor)은 config::kDirConfigEditor 를 바로 쓴다
        // ------------------------------------------------------------------------------
        /**
         * @brief 에디터가 쓰는 파일 이름입니다. 이름은 코드가 정하고 설정 파일이 바꾸지 않는다. 설정 파일이 자기 위치와
         *        이웃 파일 이름을 정하면 그 설정 파일을 찾는 경로가 순환한다. 임포트 설정 둘만 `Config/Editor`(사람이 쓴다)에 있고, 나머지는 `State/Editor`(앱이 쓴다)에 있다.
         */
        static constexpr const utf8* kImguiINIFileName               = "imgui.ini";
        static constexpr const utf8* kPanelVisibilityFileName        = "windows.json";             ///< 패널 가시성(`EditorPanelVisibility`, 리플렉션 JSON)
        static constexpr const utf8* kAnimationGraphCanvasFileName   = "AnimationGraph.json";      ///< 노드 에디터 캔버스 상태
        static constexpr const utf8* kDialogueGraphCanvasFileName    = "DialogueGraphEditor.json"; ///< 노드 에디터 캔버스 상태
        static constexpr const utf8* kAudioGraphCanvasFileName       = "AudioGraphEditor.json";    ///< 소리 그래프 캔버스 상태(노드 위치는 그래프 데이터에 있다)
        static constexpr const utf8* kMaterialGraphCanvasFileName    = "MaterialGraphEditor.json"; ///< 머티리얼 그래프 캔버스 상태(노드 위치는 그래프 데이터에 있다)
        static constexpr const utf8* kAnimationGraphDocumentFileName = "AnimationGraphData.xml";   ///< 경로가 없는 애니메이션 그래프 문서
        static constexpr const utf8* kDialogueGraphDocumentFileName  = "DialogueGraphData.xml";    ///< 경로가 없는 대화 그래프 문서
        static constexpr const utf8* kSpriteClipDocumentFileName     = "SpriteClip.xml";           ///< 경로가 없는 스프라이트 클립 문서
        static constexpr const utf8* kTextureImportConfigFileName    = "TextureImportConfig.json";
        static constexpr const utf8* kModelImportConfigFileName      = "ModelImportConfig.json";
        /** @brief 에디터 팩(`constant::path::kEditorPack`) 안의 글꼴 폴더 이름입니다. */
        static constexpr const utf8* kFontsFolderName = "fonts";
        /** @brief 에디터 팩의 `fonts/` 안에 있는 아이콘 폰트 파일 이름입니다(`EditorDefaultAssets::_iconGlyphTable` 과 짝). */
        static constexpr const utf8* kIconFontFileName = "sw_editor_icons.ttf";

        /**
         * @brief 에셋 폴더 id(`game/maps/hub` · `editor/theme`)의 디스크 폴더를 반환합니다. 폴더가 없으면 빈 문자열입니다.
         * @details 에셋 경로 해석은 `AssetPaths::toDiskPath` 를 사용해 마운트된 도메인도 처리한다.
         */
        static DiskPath findContentFolder( string_view folderID );
        /**
         * @brief 디스크 경로 @p diskPath 가 든 체크아웃의 콘텐츠 루트입니다 — 가장 가까운 조상 `Content`(`constant::path::kContentFolder`).
         *        작업 도메인 폴더 아래는 그 부모(실행 뿌리)입니다. 콘텐츠 루트 아래가 아니면 없음입니다.
         * @details 콘텐츠 루트를 받지 않는 임포터 내부(결과의 형식 폴더 · 중첩 원본 자취)가 쓴다.
         *          루트를 아는 쪽은 그 루트로 `AssetPaths::toContentAssetID` 를 부른다. 돌려주는 루트는 쓰기 경로(`AbsolutePath`)라 받는 경로도 그 형식이다.
         *          읽기 전용 `DiskPath` 를 글로 되돌려 쓰기 경로를 다시 짓지 않는다.
         */
        [[nodiscard]] static optional<AbsolutePath> findContentRootOf( const AbsolutePath& diskPath );
        /**
         * @brief 에디터 범위의 에셋 경로 해석(`AssetPaths` — id ↔ 디스크, 붙인 도메인)입니다. 없으면 멈춘다.
         * @details 패널 View 가 서비스 창구(`EditorSubsystems.h`)를 보지 않고 경로를 풀게 여기를 지난다(`docs/agents/EditorUI.md` MVVM 계약). 경로 해석은 읽기만 한다.
         */
        static const AssetPaths& getAssetPaths();
        /**
         * @brief 읽을 자리를 디스크 경로로 풉니다. 절대 경로는 그대로, 에셋 id 는 `AssetPaths::findLooseFile`(있는 것)로 푼다. 없으면 비어 있다.
         * @details `resolveWritePath` 의 짝이다. 있는 파일에서 둘은 같은 자리를 낸다.
         */
        [[nodiscard]] static optional<DiskPath> resolveReadPath( string_view pathOrAssetID );
        /**
         * @brief 쓸 자리를 디스크 경로로 풉니다. 파일 대화상자가 준 절대 경로는 그대로, 에셋 id 는 `AssetPaths::toDiskPath` 로 푼다. 풀지 못하면 비어 있다(이유는 `AssetPaths` 가 남긴다).
         * @details 엔진 `AssetPaths` 는 id 만 받고 디스크 경로인지 추측하지 않는다. 저장 대화상자 경로와 문서 id 가 함께 오는 에디터 쓰기 자리만 이 갈래를 지난다.
         */
        [[nodiscard]] static optional<DiskPath> resolveWritePath( string_view pathOrAssetID );
        /** @brief 씬 파일 대화상자가 처음 여는 폴더(활성 게임 팩의 `maps`)입니다. 없으면 빈 문자열이고 대화상자가 정한다. 새 씬을 저장할 자리라 게임 팩 하나다. */
        static string getSceneDialogFolderPath();
        /**
         * @brief 활성 게임이 싣는 팩 루트(`ContentPackList`, 게임 팩이 먼저)입니다. 활성 게임이 없으면 비어 있다.
         * @details 게임의 콘텐츠를 훑는 편집기 자리(콘텐츠 브라우저 루트 · 데이터 표 · 맵 검사 · 현지화 수집)가 이것으로 게임의 팩을 본다. 목록을 읽지 못하면 이유를 남기고 비어 있다.
         */
        [[nodiscard]] static vector<string> collectGamePackRoots();
        /** @brief 활성 게임이 싣는 팩마다 팩 안 폴더 @p folder(`data`)의 디스크 자리입니다. 그 폴더가 없는 팩은 건너뛴다. */
        [[nodiscard]] static vector<DiskPath> collectGamePackFolders( string_view folder );

        /**
         * @brief 에디터가 쓰는 상태 폴더 <Project>/build/State/Editor 를 반환합니다. 없으면 만듭니다. `-gv_editorStateDir=<폴더>` 를 주면 그 폴더를 씁니다.
         * @details 도킹(`imgui.ini`, `windows.json`), 이름 붙인 레이아웃, 노드 캔버스, 경로가 없는 도구 문서, 환경설정(테마 포함 `EditorPreferences.json`), gv 프리셋이
         *          여기에 있다. 사람이 고쳐서 커밋하는 `Config/` 와 나눈다. 언리얼의 `Saved/`, 유니티의 `UserSettings/` 와 같다.
         * @return 디스크 경로 형식입니다(I/O 에 그대로 넘기고 `join` 으로 잇는다).
         */
        [[nodiscard]] static AbsolutePath getEditorStateFolder();

        /**
         * @brief State/Editor 아래 상태 파일의 절대 경로를 반환합니다.
         * @return 디스크 경로 형식입니다. @p pFileName 이 비면 빈 경로입니다(그 경로의 I/O 는 실패한다).
         */
        [[nodiscard]] static AbsolutePath resolveEditorStateFile( const utf8* pFileName );
    };
} // namespace sw::editor
