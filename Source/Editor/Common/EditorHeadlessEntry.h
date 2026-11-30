/**
 * @file EditorHeadlessEntry.h
 * @brief 에디터 모듈 표의 헤드리스 항목(`EditorAPI::importAssets` · `runLocalizationTask` · `validateAssetReferences`)이 가리키는 구현입니다.
 * @details 표를 채우는 매크로(`SW_IMPLEMENT_EDITOR_MODULE`)와 항목마다 한 파일인 정의(`AssetImportEntry.cpp` · `LocalizationToolEntry.cpp` · `AssetReferenceCheckEntry.cpp`)가 이 선언을 함께 본다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    class ISubsystemLocator;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorHeadlessEntry
     * @brief 에디터 인스턴스 · 창 · RHI 없이 부르는 헤드리스 작업입니다. 인스턴스가 없어 @p pService 를 그 호출 동안만 에디터 서비스로 묶는다.
     * @details 콘텐츠 루트와 로거는 호스트(Engine)가 이미 세워 두었어야 하고, 리플렉션 프로퍼티를 보는 작업은 모든 타입 공급자 모듈이 올라온 뒤에 부른다.
     */
    struct EditorHeadlessEntry
    {
        /**
         * @brief 콘텐츠 트리의 @p kind(`EditorImportKind`) 원본을 그 폴더의 `import.stamp` 와 대조하고, @p writeMode(`WriteMode`)가 Apply 면 어긋난 것을 임포트합니다.
         * @details @p pService 가 있으면 텍스처 압축이 작업 시스템(`TaskSubsystem`)으로 나뉜다. 없으면 한 스레드로 돈다.
         * @return 남은 문제 수입니다. 설정을 읽지 못하거나 모르는 종류 · 모드면 음수입니다.
         */
        static int32 importAssets( uint32 kind, uint32 writeMode, const ISubsystemLocator* pService );
        /**
         * @brief 로컬라이제이션 작업 @p task(`EditorLocalizationTask`) 하나를 돌립니다. 소스 트리 · 콘텐츠 트리가 있어야 합니다.
         * @details @p pPoPath 는 `ImportPo` 에서만 읽고, @p pProjectArgument 가 비면(nullptr 포함) 엔진 프로젝트와 활성 게임 팩의 프로젝트 전부입니다.
         * @return 0 이면 성공(확인 모드는 표가 최신), 아니면 실패입니다.
         */
        static int32 runLocalizationTask( uint32 task, const utf8* pPoPath, const utf8* pProjectArgument, const ISubsystemLocator* pService );
        /**
         * @brief 글 에셋 · 테스트 CMake 의 경로 칸이 모두 있는 것을 가리키는지, 리플렉션 `AssetPath` 프로퍼티가 모두 칸 목록(`Config/Dev/AssetReferenceFields.json`)에 있는지 검사합니다.
         * @return 문제 수입니다(0 이면 통과). 칸 목록이나 트리를 읽지 못하면 음수입니다.
         */
        static int32 validateAssetReferences( const ISubsystemLocator* pService );
    };
} // namespace sw::editor
