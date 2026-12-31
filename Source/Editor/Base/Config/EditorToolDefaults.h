/**
 * @file EditorToolDefaults.h
 * @brief Config/Editor/EditorToolDefaults.json 에서 읽는 에디터 도구 시드입니다(배포용 Resource 데이터가 아닙니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 1) EditorToolDefaults: 맵 · 아틀라스 · 폰트 시드
    //    사람이 적는 파일이고, 앱은 다시 쓰지 않는다(앱이 쓰는 것은 EditorAppearanceConfig). 에디터 자기 파일 · 폴더 이름은 코드 상수(`EditorPaths::k…FileName`)다
    // ------------------------------------------------------------------------------

    /**
     * @brief EditorToolDefaults.json 의 에디터 도구 시드입니다.
     * @details 읽기는 `JSONSerializer` 가 PROPERTY 그래프로 합니다. 필드를 추가하면 읽기가 따라옵니다(손으로 파싱하지 않습니다).
     *          값의 원본은 json 파일 하나이고 이 헤더는 형식만 가진다. `Required` 칸의 초기값은 형식일 뿐 기본값이 아니다 — 파일에 없으면 읽기가 실패한다.
     */
    REFLECT()
    struct EditorToolDefaults
    {
        REFLECT_BODY();
        PROPERTY()
        DataPath _defaultMap; ///< 타일맵 패널이 처음 여는 맵(에셋 경로, 칸이 없으면 없음)
        PROPERTY()
        DataPath _warpMap; ///< 타일맵 패널의 워프 대상 기본값(에셋 경로, 칸이 없으면 없음)
        PROPERTY()
        DataPath _spriteAtlas; ///< 스프라이트 클립 패널의 기본 아틀라스(에셋 경로, 칸이 없으면 없음)
        PROPERTY( Required )
        DataPath _uiPreviewDocument; ///< UI 미리보기 패널이 처음 여는 UI 문서(에셋 경로)

        PROPERTY( Required, WriteTarget )
        DataPath _inputReplayFile; ///< 입력 맵 패널의 리플레이 탭이 처음 가리키는 .swreplay 파일(에셋 경로). 녹화가 이 파일을 쓰므로 아직 없을 수 있다
        PROPERTY( Required )
        DataPath _editorInputMap; ///< 에디터 단축키 · 몸짓의 입력 맵(에셋 경로, `EditorInputActionSubsystem` — 패널마다 레이어)

        PROPERTY( Required )
        vector<DataPath> _listPreviewSky{}; ///< 미리보기 창의 하늘 고르기에 뜨는 하늘 프리팹(뿌리에 `SkyComponent`). 기본 그러데이션 하늘은 늘 첫 칸이라 적지 않는다

        PROPERTY( Color, Required )
        float4 _clearColor{}; ///< 씬 뷰 · 게임 뷰 렌더 타깃 클리어 색

        PROPERTY( Required )
        bool _bThumbnailBloom{}; ///< 에셋 썸네일에 블룸을 건다. 작은 카드에는 번짐이 모양을 가려 끈다(언리얼 썸네일 렌더도 고급 효과를 끈다)

        PROPERTY( Required )
        uint32 _undoMaxCommandCount{}; ///< 되돌리기 스택 하나(메인 · 문서 창마다)의 명령 수 한도 — 넘으면 가장 오래된 것부터 버린다(`UndoBufferLimit`)
        PROPERTY( Required )
        uint32 _undoBufferMegabytes{}; ///< 되돌리기 스택 하나가 쥘 바이트 한도(MB) — 언리얼 에디터 설정 Undo Buffer Size 와 같은 값이다(감사 E-13)
        PROPERTY( Required, Units = s )
        Duration _documentAutosave{}; ///< 문서 패널 자동 저장 사본의 주기 —dirty 문서를 이만큼마다 세션 폴더에 사본으로 둔다(`EditorDocumentAutosaveScheduler`, 감사 E-1)
        PROPERTY( Required, Min = 1 )
        uint32 _fileDropMaxMegabytes{}; ///< OS 에서 콘텐츠 브라우저로 놓은 파일 하나의 최대 크기(MB) — 넘으면 임포트하지 않고 거른다(`ContentBrowserFileDropPlan`)
        PROPERTY( Required, Min = 1 )
        uint32 _fileDropMaxCount{}; ///< 한 번 놓기에 임포트하는 최대 파일 수 — 넘은 뒤의 파일은 거른다(폴더 통째 놓기로 메인 스레드가 오래 서지 않게)

        /**
         * @brief 실행 중에 다시 읽을 애셋 확장자입니다. 비우면 처리기가 있는 확장자 전부를 봅니다.
         * @details 무엇을 감시할지는 설정이 정하고, 다시 읽는 방법이 있는지는 코드가 정합니다(`AssetHotReloadSubsystem` 의 처리기 테이블).
         *          처리기가 없는 확장자를 적으면 경고를 남기고 뺍니다. 감시만 하고 아무 일도 하지 않는 항목을 만들지 않습니다.
         *          변경이 쏟아지는 폴더를 잠시 빼고 싶을 때 이 목록을 좁히면 됩니다.
         */
        PROPERTY()
        vector<string> _listHotReloadExtension{};

        /**
         * @brief 에디터 시드 파일의 절대 경로입니다 — 프로젝트 루트(`ProcessRoots::_project`) 아래 `config::kFileRuntimeEditorToolDefaults`(Config/Editor/EditorToolDefaults.json).
         * @details 읽기(`loadFromHost`)와 리로드 판정(`EditorToolDefaultsReloadSubsystem`)이 이 하나로 같은 자리를 본다(R7).
         */
        [[nodiscard]] static AbsolutePath getHostPath();

        /**
         * @brief 에디터 시드를 `getHostPath()` 에서 로드합니다.
         * @return 읽었으면 true. 파일이 없거나 깨졌거나 `Required` 칸이 빠졌으면 false 이고 값은 그대로다(오류는 키 이름과 함께 로그에 남는다).
         *         대신 쓸 기본값은 없다 — 기동은 이 실패로 멈춘다.
         */
        [[nodiscard]] bool loadFromHost();
    };
} // namespace sw::editor
