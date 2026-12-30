/**
 * @file StreamingCellPreview.h
 * @brief 열린 씬을 쿠커처럼 셀로 나눠 본 결과입니다. 에디터 Streaming Cells 창과 개발 명령 `world.cells` 가 쓴다.
 * @details 나누기는 엔진의 `SceneCellSplitter::split` 한 길이라 쿠커 · 소스 실행과 같은 결과다. EngineDev 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

namespace sw
{
    class Scene;

    /** @brief 열린 씬을 쿠커처럼 셀로 나눠 본 결과입니다. id 는 모두 미리 본 씬의 런타임 오브젝트 id 입니다. */
    struct StreamingCellPreview
    {
        /** @brief 셀 하나의 미리보기 — 쿠킹이 그 셀에 실을 씬 오브젝트(열린 씬의 오브젝트 id)입니다. */
        struct Cell
        {
            StreamingCellCoord _cell{};
            vector<uint64>     _listObjectID;
        };

        vector<Cell>                   _listCell;           ///< z, x 오름차순(쿠킹본과 같다)
        vector<uint64>                 _listAlwaysLoadedID; ///< 기본 목록(늘 올라 있거나 자리가 없는 씬 오브젝트)
        vector<StreamingCellReference> _listViolation;      ///< 셀을 넘는 참조. 비어 있지 않으면 쿠킹이 실패한다. 씬에 없는 쪽(되돌릴 수 없는 파일 id)은 0 이다

        /**
         * @brief 열린 씬 @p scene 을 쿠커처럼 셀로 나눠 본 결과를 그 씬의 오브젝트 id 로 채웁니다(에디터 Streaming Cells 창 · 개발 명령 `world.cells`).
         * @details 씬을 문서로 쓰고(`Scene::serializeToDocument`) `SceneCellSplitter::split` 로 나눈 뒤, 파일 id 를 씬의 런타임 id 로 되돌린다
         *          (`Scene::collectSavedIDMap`) — 쿠킹이 실패할 참조를 쿠킹 전에 그 오브젝트로 짚게.
         * @return 셀을 넘는 참조 말고 다른 이유로 나누지 못했으면(스트리밍하지 않는 씬 · 문서로 쓰지 못함 · 격자 · 프리팹) false 이고 오류를 남긴다.
         *         셀을 넘는 참조가 있으면 true 이고 `_listViolation` 이 찬다(셀 목록은 비어 있다).
         */
        [[nodiscard]] SW_DEV_ENGINE_API static bool rebuild( Scene& scene, StreamingCellPreview& outPreview );
    };
} // namespace sw
