/**
 * @file EditorAssetIndexJob.h
 * @brief 콘텐츠 트리 분류 색인을 워커에서 만드는 잡입니다(`EditorAssetClassifier::collectEntries`).
 * @details 공통 규약(락 · 세대 · 완료 플래그)은 `EditorBackgroundJob` 에 있고 이 잡은 입력 형식과 작업 본문만 가진다.
 *          헤더는 결과 값 헤더와 잡 뼈대만 include 한다 — 패널 Model 이 잡을 값으로 들어도 커맨드 동작이 View 로 새지 않는다
 *          (`Config/Rules/Layers/EditorLayers.toml` 의 `[panelViewAllowed]`). 작업 본문이 부르는 커맨드는 .cpp 가 include 한다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Types.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexEntry.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /**
     * @class EditorAssetIndexJob
     * @brief 콘텐츠 트리 분류 인덱스를 워커에서 만듭니다.
     */
    class EditorAssetIndexJob final : public EditorBackgroundJob<EditorBackgroundNoInput, vector<EditorAssetIndexEntry>>
    {
    public:
        /** @brief 워커에 에셋 스캔을 요청합니다. */
        void request();

    private:
        static void runJob( const TaskArgs& args );
    };
} // namespace sw::editor
