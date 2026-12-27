#include "pch.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Common/Asset/LipSyncImporter.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorThemeColorKey.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Graph/AudioGraphDef.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 오디오 — 이퀄라이저 막대 썸네일. */
        const EditorThumbnailActions s_audioActions{ &EditorAssetThumbnailRenderer::drawAudio };

        /** @brief 음성 원본 규칙입니다. 음성도 소리라 종류는 오디오이고, 바뀌면 의존 산출물인 비즘 트랙을 다시 굽는다(유니티 AssetPostprocessor 의 의존 재임포트 자리). */
        struct AudioAssetTypeActionsInternal
        {
            static EditorAssetMatchRule makeVoiceSourceRule()
            {
                EditorAssetMatchRule rule = EditorAssetMatchRule::importSource( VisemeTrack::kVoiceFolder, EditorAssetMatchPriority::Path, { nullptr, nullptr, &LipSyncImporter::importChangedSources } );
                rule._pfnAcceptPath       = &LipSyncImporter::isRawVoicePath;
                return rule;
            }
        };

        /** @brief 소리 클립과 소리 그래프입니다. 그래프는 클립 캐시가 읽어 둔 것을 오디오 서비스가 다시 굳힌다(엔진 캐시 `AudioData`). */
        const EditorAssetMatchRule kArrAudioRule[] = {
            AudioAssetTypeActionsInternal::makeVoiceSourceRule(),
            EditorAssetMatchRule::engineType( AudioClipData::kAssetType ),
            EditorAssetMatchRule::engineType( AudioGraphDef::kAssetType, { AssetReloadRoute::kAnyCacheHoldingPath } ),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Audio, AudioClipData::kAssetType.getNameText(), 600, "Audio", "Audio", nullptr, SW_EDITOR_ICON_NAME( "Audio" ), SW_THEME_COLOR_KEY( "Asset", "Audio" ), true, true, kArrAudioRule, nullptr, &s_audioActions );
} // namespace sw::editor
