/**
 * @file EditorToolAssetCommands.h
 * @brief 애니메이션 그래프, 대화 그래프, 타일맵, 스프라이트 클립, 프리팹 오버라이드의 파일 입출력을 담당합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Commands/Asset/PrefabOverrideItem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Engine/Data/Content/AssetID.h"

namespace sw
{
    struct TileMapData;
    struct TileSetContent;

    class AnimationGraphAsset;
    class DialogueGraphAsset;
    class GameObject;
    class SequenceAsset;
    class SpriteClipAsset;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    enum class AssetWriteResult : uint8; // AssetWriter.h

    /**
     * @class EditorToolAssetCommands
     * @brief 도구 패널의 파일 입출력을 ImGui 없이 수행합니다.
     * @details 도구 문서 여섯 종류(애니메이션 그래프, 대화 그래프, 타일맵, 타일셋, 스프라이트 클립, 시퀀스)는 입구 `loadToolDocument` · `saveToolDocument`
     *          하나씩을 쓰고 문서 형식으로 종류를 고른다. 실패는 모두 같은 형식으로 알린다. 읽지 못하면 경고
     *          `Could not read the <종류> '<경로>'` 를, 저장하지 못하면 오류 `Failed to save the <종류> ...` 를 남긴다.
     */
    class EditorToolAssetCommands
    {
    public:
        /**
         * @brief 도구 문서 하나를 읽습니다. 파일이 없으면 `Missing`(새 문서), 읽으면 `Loaded`, 있는데 읽지 못하면 `Malformed` 입니다.
         * @details @p TDocument 는 `AnimationGraphAsset` · `DialogueGraphAsset` · `TileMapData` · `TileSetContent` · `SpriteClipAsset` · `SequenceAsset` 중 하나다
         *          (실체화는 .cpp 에 있다). @p path 가 비면 애니메이션 그래프 · 대화 그래프 · 스프라이트 클립은 `State/Editor` 의 기본 문서를 연다.
         *          @p pOutStatus 가 있으면 패널 상태 문구를 쓴다. 스프라이트 클립은 클립 문서가 아닌 이미지 경로면 읽지 않고 그 이미지를 아틀라스로 삼아 `Loaded` 다.
         *          형식은 런타임 타입 하나가 읽고 쓴다(타일셋은 `TileSetAsset::loadFromDetachedText`). 에디터가 따로 파서를 두지 않는다.
         */
        template <typename TDocument>
        static ToolAssetLoadResult loadToolDocument( TDocument& outData, string_view path = {}, string* pOutStatus = nullptr );
        /** @brief 도구 문서 하나를 씁니다. 옆에 쓴 사본을 되읽은 뒤에만 원본을 덮고, 되읽지 못하면 false 입니다. 형식은 `loadToolDocument` 와 같은 여섯입니다. */
        template <typename TDocument>
        [[nodiscard]] static bool saveToolDocument( AssetWriter& writer, const TDocument& data, string_view path = {} );
        /** @brief 도구 문서 경로(에셋 id 또는 절대 경로)에 파일이 있으면 true 입니다. 읽기(`loadToolDocument`)와 같은 해석이다(R7) - 입력란의 "불러오기 전에 있나" 확인이 쓴다. */
        [[nodiscard]] static bool hasToolDocument( string_view path );
        /** @brief 문서 저장 결과의 상태 줄 글입니다(공용 `EdStatus` 의 저장함 · 저장 못 함). 문서 창마다 제 키를 두지 않는다. */
        [[nodiscard]] static string describeSaveResult( bool bSaved, string_view path );
        /** @brief 글 문서를 저장 문(`AssetWriter::writeText`)으로 쓴 결과의 상태 줄 글입니다(저장함 · 읽기 전용이거나 밖에서 바뀜 · 쓰기 실패). */
        [[nodiscard]] static string describeWriteResult( AssetWriteResult result );
        /**
         * @brief 선택한 오브젝트가 프리팹 인스턴스면 그 프리팹의 CDO 와 비교해 오버라이드 목록을 채웁니다.
         * @details 인스턴스의 프리팹은 인스턴스가 정한다 — 포커스된 에셋(@p focusedPrefabPath)은 인스턴스가 없을 때 그 프리팹의 중첩 목록을 보이는 데만 쓰고 비교하지 않는다.
         *          포커스된 프리팹과 다른 오브젝트를 비교하면 "모두 적용" 이 그 오브젝트로 프리팹 파일을 덮는다.
         */
        static void collectPrefabOverrides( sw::GameObject* pObject, string_view focusedPrefabPath, string& outPrefabPath,
                                            string& outInstanceName, vector<PrefabOverrideItem>& outListOverride,
                                            vector<string>& outListNestedPrefab );

        /**
         * @brief 인스턴스와 프리팹 기본값(CDO)의 컴포넌트 프로퍼티 차이를 모읍니다.
         * @details 컴포넌트는 안정 키(`타입#n`)로 짝짓고, 값은 `PropertySerializer` 한 벌로 비교하고 기록한다. 타입 이름으로 짝지으면 같은 타입의
         *          두 번째 컴포넌트가 첫 번째의 원형과 비교되고, 비트필드를 바이트째 비교하면 같은 바이트의 다른 플래그까지 오버라이드로 보이므로 주의한다.
         */
        static void collectComponentOverrides( GameObject* pInstance, const GameObject* pCdo, vector<PrefabOverrideItem>& outListOverride );
        /**
         * @brief 오버라이드 하나를 템플릿 기본값으로 되돌립니다. 원형은 `EditorDefaultObjectSubsystem::loadPrefabDefaultObject` 의 것입니다(`revertComponentOverride`).
         * @return 되돌렸으면 true 입니다. 프리팹 인스턴스가 아니거나 원형이 없거나 값을 옮기지 못하면 false 이고 항목은 그대로입니다.
         */
        [[nodiscard]] static bool revertPrefabOverride( sw::GameObject* pInstance, PrefabOverrideItem& item );
        /**
         * @brief 오버라이드 하나를 원형(CDO)의 값으로 되돌리고 되돌리기 기록을 남깁니다. 값을 옮기지 못하면 false 이고 항목은 그대로입니다.
         * @details 그 프로퍼티만 옮기고(비트필드는 그 비트만, 컨테이너는 원소째) 컴포넌트에 알린다(`onPropertyChanged`). 알리지 않으면
         *          되돌린 값이 화면에 반영되지 않는다.
         */
        [[nodiscard]] static bool revertComponentOverride( GameObject* pInstance, const GameObject* pCdo, PrefabOverrideItem& item );
        /** @brief 인스턴스 상태를 그 인스턴스의 프리팹 템플릿에 저장합니다. 쓸 프리팹을 부르는 쪽이 고르지 못한다. 프리팹 인스턴스가 아니면 false 입니다. */
        [[nodiscard]] static bool applyPrefabOverridesToAsset( sw::GameObject* pInstance );
        /** @brief 인스턴스를 그 프리팹의 CDO 로 되돌립니다. 프리팹 인스턴스가 아니면 false 입니다. */
        [[nodiscard]] static bool revertAllPrefabOverrides( sw::GameObject* pInstance );
        /** @brief @p pObject 가 인스턴스인 프리팹의 경로입니다(`EditorWorkspaceSubsystem::findPrefabPath`). 프리팹 인스턴스가 아니거나 작업 공간이 없으면 빈 글입니다. */
        [[nodiscard]] static string findInstancePrefabPath( const sw::GameObject* pObject );
    };
} // namespace sw::editor
