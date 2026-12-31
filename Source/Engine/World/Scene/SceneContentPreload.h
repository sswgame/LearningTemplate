/**
 * @file SceneContentPreload.h
 * @brief 씬 콘텐츠가 쓸 에셋을 짓기 · 시작하기 앞에 비동기로 읽는 일의 공용 자리입니다 — 여는 씬 · 스트리밍 셀 · 하위 레벨 · 플레이 시작 · 게임 기능의 카탈로그가 같은 설정(`gv_scenePreload*`)으로 읽습니다.
 * @details 언리얼 World Partition 셀 · 레벨 인스턴스가 패키지의 하드 참조를 비동기로 다 올린 뒤에 월드에 더하고, 유니티 Addressables 가 의존 번들을 먼저 받는 자리와 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Scene/SceneDocument.h"

namespace sw
{
    class AssetManager;
    class PreloadJob;
    class Scene;

    /**
     * @class SceneContentPreload
     * @brief 나중에 짓거나 시작할 콘텐츠 한 덩이(셀 · 하위 레벨 · 플레이 시작 · 게임 기능의 카탈로그)의 미리 읽기입니다. 부르는 쪽이 프레임마다 `update`(플레이 시작은 `updateForPlay`)를 묻고, 다 읽은 프레임에 이어 갑니다. 게임 스레드에서만 씁니다.
     * @details 읽은 것은 이 객체가 사라지거나 `release` 할 때까지 붙든다 — 내렸다 다시 올리는 셀이 다시 읽지 않는다.
     */
    class SW_API SceneContentPreload
    {
    public:
        SceneContentPreload();
        ~SceneContentPreload();
        SceneContentPreload( const SceneContentPreload& )            = delete;
        SceneContentPreload& operator=( const SceneContentPreload& ) = delete;

        /** @brief 미리 읽기를 켰으면 true 입니다(`gv_scenePreload`). */
        static bool isEnabled();
        /** @brief 경로 @p listAsset 의 닫힌 집합을 읽어 @p pAssetManager 의 캐시에 붙드는 세트를 만듭니다. 비었거나 껐으면 nullptr 입니다. @p pAssetManager 가 nullptr 이면 붙들지 않고 읽기만 합니다. */
        [[nodiscard]] static unique_ptr<PreloadJob> createJob( AssetManager* pAssetManager, vector<string> listAsset );
        /**
         * @brief 씬 오브젝트 @p listNode 를 지으면 게임 스레드가 그 자리에서 읽을 에셋(프리팹 · 컴포넌트 칸의 공유 에셋)을 글에서 모아 @p outListAsset 에 채웁니다(비우고 채우며, 없는 파일은 뺀다).
         * @details 쿠킹 목록(`ScenePreloadList`)이 없는 소스 실행의 하위 레벨 · 셀이 쓴다. XML 을 읽으므로 워커에서 부른다.
         */
        static void collectNodeAssetPaths( const vector<SceneDocument::GameObjectNode>& listNode, vector<string>& outListAsset );

        /**
         * @brief 한 프레임 진행하고, 지어도 되면 true 입니다. 첫 부름이 읽을 목록을 정합니다.
         * @param listNode 지을 씬 오브젝트 — 아직 캐시에 없는 프리팹을 모읍니다(프리팹이 쓰는 에셋은 세트가 따라간다).
         * @param listAsset 그밖에 읽을 에셋 경로(쿠킹 목록)입니다.
         */
        [[nodiscard]] bool update( const vector<SceneDocument::GameObjectNode>& listNode, const vector<string>& listAsset );
        /**
         * @brief 이미 지은 씬 @p scene 의 플레이 시작 앞 미리 읽기를 한 프레임 진행하고, 시작해도 되면 true 입니다. 첫 부름이 그 씬의 컴포넌트가 가리키는 에셋을 모읍니다.
         * @details 씬 전환을 거치지 않고 시작하는 월드(에디터 플레이 · 에디터 없는 호스트 · 넷 시뮬레이션)가 `beginPlay` 앞에 기다린다. 결정적 실행은 요청만 내고 기다리지 않는다(시작 프레임이 읽기 속도에 달리지 않게).
         */
        [[nodiscard]] bool updateForPlay( const Scene& scene );
        /** @brief 엔진 기본 에셋 표의 경로 가운데 플레이가 처음 쓸 때 읽을 것을 @p inoutListAsset 끝에 더합니다. */
        static void appendDefaultAssetPaths( vector<string>& inoutListAsset );
        /** @brief 목록을 정했고 다 읽었으면(실패 포함) true 입니다. */
        bool isReady() const;
        /** @brief 읽기를 놓고 처음 상태로 돌아갑니다. 다음 `update` 가 다시 모읍니다. */
        void release();

    private:
        unique_ptr<PreloadJob> _pJob;     ///< 읽을 것이 없었으면 nullptr
        uint8                  _bStarted; ///< 읽을 목록을 정했다
    };
} // namespace sw
