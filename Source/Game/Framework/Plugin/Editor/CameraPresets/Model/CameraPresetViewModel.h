/**
 * @file CameraPresetViewModel.h
 * @brief 카메라 프리셋 창의 모델 — 프리셋 파일(카탈로그 원문과 런타임 사본), 고른 프리셋 · 대상 요, 시점 칸 편집, 미리보기 씬의 대상 캡슐, 고른 프리셋을 풀어 낸 뷰포트 카메라 자리. ImGui 를 모릅니다.
 * @details 패널(`CameraPresetPanel`)은 미리보기 씬 · 뷰포트를 쥐고(`EditorPreviewPanel`) 목록 · 칸을 그리며, 모델이 낸 자리에 뷰포트 카메라를 놓기만 한다 —
 *          에디터 VFX · 메시 미리보기 `Model/` 과 같은 선이다(Cinemachine 의 프리셋 데이터와 Scene 뷰 미리보기가 나뉜 것과 같다). 씬은 패널이 넘긴다.
 *          원문 · 되돌리기 · 저장 지점은 기반(`CatalogDomainEditModel`)이 든다. 시점 칸을 고치면 고친 원문을 런타임 로더(`CameraPresetCatalog`)가 먼저 읽고, 읽히는 글만 되돌리기 한 단계로 들어간다.
 *          미리보기는 저장하지 않은 편집까지 든 이 사본으로 그린다(Cinemachine 가상 카메라의 값을 고치면 Scene 뷰가 바로 따라오는 것과 같다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/Workspace/Selection/ListSelection.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    class Scene;
} // namespace sw

namespace sw::editor
{
    /** @brief 뷰포트 자유 카메라에 놓을 자리입니다(뷰포트 요 · 피치 규약 — 시선 = (-sin 요 cos 피치, -sin 피치, -cos 요 cos 피치)). */
    struct CameraPresetViewportPose
    {
        float3  _position{};
        float32 _yaw{ 0.0f };
        float32 _pitch{ 0.0f };
        float32 _fieldOfViewY{ 0.0f };
    };

    /**
     * @class CameraPresetViewModel
     * @brief 카메라 프리셋 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class CameraPresetViewModel final : public CatalogDomainEditModel
    {
    public:
        // `<View>` 의 수 칸 이름입니다(런타임 `CameraViewDef` 의 PROPERTY 철자). 각(`pitch` · `yaw`)의 글은 도다.
        static constexpr const utf8* kDistanceAttribute = "distance";
        static constexpr const utf8* kPitchAttribute    = "pitch";
        static constexpr const utf8* kYawAttribute      = "yaw";
        /** @brief 대상 요의 기본값(도)입니다 — 대상이 +Z 를 본다. */
        static constexpr float32 kDefaultTargetYawDegrees = 0.0f;

        explicit CameraPresetViewModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 새 미리보기 씬 @p scene 에 대상(캡슐) 하나를 바닥에 세웁니다. 새 씬의 카메라를 프리셋 자리에 다시 놓게 한다. */
        void populateScene( Scene& scene );

        /** @brief 런타임 로더가 읽은 프리셋 표입니다. `getPresetCount` 가 0 이면(읽지 못한 문서) 보지 않는다. */
        const CameraPresetCatalog& getCatalog() const { return _catalog; }
        /** @brief 고르고 고칠 수 있는 프리셋 수입니다. 읽지 못한 문서는 0 입니다. */
        uint32 getPresetCount() const { return static_cast<uint32>( _listPresetElement.size() ); }
        int32  getSelectedIndex() const { return _selectedIndex.get(); }
        /** @brief 고른 프리셋입니다. 고르지 않았으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const CameraPresetDef* findSelectedPreset() const;
        /** @brief 프리셋 @p presetIndex 를 고르고 다음 `takeViewportPose` 가 카메라를 놓게 합니다. */
        void selectPreset( size_t presetIndex );
        /** @brief 슬라이더가 직접 고치는 대상 요(도)입니다. 고쳤으면 `markViewportDirty` 를 부릅니다. */
        float32& getMutableTargetYawDegrees() { return _targetYawDegrees; }
        /** @brief 다음 `takeViewportPose` 가 카메라를 다시 놓게 합니다. */
        void markViewportDirty() { _bViewportDirty = SW_TRUE; }

        /**
         * @brief 카메라를 놓아야 하면(프리셋 · 시점 칸 · 대상 요 · 씬이 바뀌었다) 고른 프리셋을 미리보기 대상에 대해 풀어 뷰포트 자리를 냅니다. 낸 뒤에는 다시 바뀔 때까지 내지 않는다.
         * @param imageSize 뷰포트 이미지 크기(픽셀). 높이가 1 이하면 화면 비율은 대상 기본값이다.
         * @return 이번에 놓아야 하면 true 이고 @p outPose 를 씁니다.
         */
        [[nodiscard]] bool takeViewportPose( const float2& imageSize, CameraPresetViewportPose& outPose );

        /**
         * @brief 고른 프리셋의 `<View>` 수 칸 @p attribute(`kDistanceAttribute` · `kPitchAttribute` · `kYawAttribute`)에 @p value 를 적습니다. `<View>` 가 없으면 더한다.
         * @details 범위 밖 값(음수 거리)은 로더가 거절해 넣지 않는다. 고른 프리셋이 없으면 false 입니다.
         */
        [[nodiscard]] bool setViewNumber( string_view attribute, float32 value );
        /** @brief 고른 프리셋의 피벗 높이(`<View offset>` 의 Y)를 적습니다. X · Z 는 그대로다. */
        [[nodiscard]] bool setViewHeight( float32 height );

        /** @brief 상태 줄 글입니다 — 편집 · 저장이 남긴 글이 있으면 그것, 없으면 읽기 결과(읽었다 · 게임이 읽지 못한다)다. 연 글이 없으면 빈 글입니다. */
        const utf8* getStatusText() const;

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 고른 프리셋의 `<View>` 에 @p attribute 를 적습니다(없는 `<View>` 는 더한다). */
        [[nodiscard]] bool setViewAttribute( const CatalogXMLNewAttribute& attribute );

    private:
        CameraPresetCatalog _catalog;           ///< 지금 원문을 런타임 로더로 읽은 사본(저장하지 않은 편집까지 든다)
        vector<int32>       _listPresetElement; ///< 프리셋마다 `<Preset>` 원소 번호(카탈로그 순서 = 문서 순서)
        ListSelection       _selectedIndex;
        float32             _targetYawDegrees;   ///< Follow · FirstPerson · ThirdPerson 이 따르는 대상 요(도)
        uint8               _bViewportDirty : 1; ///< 다음 `takeViewportPose` 가 뷰포트 카메라를 프리셋 자리에 놓는다
    };
} // namespace sw::editor
