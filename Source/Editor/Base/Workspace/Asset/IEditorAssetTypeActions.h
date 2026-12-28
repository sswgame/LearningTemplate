/**
 * @file IEditorAssetTypeActions.h
 * @brief 애셋 종류별 에디터 동작(썸네일, 열기, 뷰포트 배치)의 인터페이스입니다. 종류 등록(`EditorAssetTypeRegistration::_pActions`)이 가리킵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

struct ImDrawList;

namespace sw
{
    struct float2;

    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    class EditorAssetIndex;

    struct EditorPlacementPose;

    /** @brief 콘텐츠 브라우저가 3D 로 렌더해 썸네일로 쓰는 대상입니다(`EditorRenderedThumbnailCache`). */
    ENUM()
    enum class EditorThumbnailSubject : uint8
    {
        None,     ///< 렌더하지 않는다 — 이미지 미리보기나 종류 그림을 쓴다
        Material, ///< 구에 그 머티리얼을 입힌다
        Mesh,     ///< 그 메시 하나를 놓는다
        Prefab,   ///< 그 프리팹을 스폰한다
    };

    /**
     * @class IEditorAssetTypeActions
     * @brief 애셋 종류 하나가 에디터에서 하는 일을 정의합니다. 언리얼의 `FAssetTypeActions` 에 해당합니다.
     * @details 보여 주는 정보(이름, 아이콘, 색)는 종류 등록(`EditorAssetTypeRegistration`)에 있고, 여기에는 동작만 둔다. 종류의 코드 파일이
     *          동작 객체를 파일 범위에 두고 그 종류의 등록 줄(`SW_EDITOR_ASSET_TYPE`)이 가리키므로, 콘텐츠 브라우저와 `EditorAssetCommands` 에는 종류별 분기가 없다.
     *          동작 레지스트리를 따로 두지 않는다 — 종류와 동작이 두 목록이면 한쪽만 등록되거나 열쇠가 어긋난다.
     *          플러그인 모듈도 파생한다(그래서 내보낸다). 모든 동작은 선택이다. false 를 반환하면 호출하는 쪽이 일반 동작(일반 문서 썸네일, 열기)으로 넘어간다.
     */
    class SW_EDITOR_API IEditorAssetTypeActions
    {
    public:
        virtual ~IEditorAssetTypeActions() = default;

        /** @brief 콘텐츠 브라우저 카드 썸네일을 그립니다. 배경과 테두리는 브라우저가 그립니다. 그리지 않으면 false 입니다. */
        virtual bool drawThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition ) const;
        /**
         * @brief 썸네일로 그릴 이미지의 엔진 에셋 경로입니다. 텍스처는 그 자신이고, 다른 그림을 쓰는 종류(머티리얼 · 스프라이트 클립 · 타일 세트)는 자기가 적은 텍스처다(`EditorThumbnailActions`). 빈 문자열이면 이미지 미리보기가 없다(기본).
         * @details 브라우저가 썸네일 캐시로 그 이미지를 읽어 그린다. 이미지가 아직 없거나 읽지 못하면 `drawThumbnail` 로 넘어간다(언리얼의 텍스처 썸네일과 같다).
         *          저작 원본(`raw/…/textures` 의 PNG)은 엔진이 읽지 못한다 — 원본을 텍스처 캐시에 넣으면 DDS 로더가 PNG 바이트를 읽고 실패했다. 원본은 그 산출물을 가리킨다.
         *          @p index 는 에디터 에셋 색인이다(워커가 짓는다). 여기서 디스크를 열지 않는다 — 보이는 카드마다 부른다. 색인이 아직 없으면(`isReady` 가 false) 색인으로 고르는 종류는 빈 글이다.
         */
        virtual string findImagePreviewPath( string_view /*path*/, const EditorAssetIndex& /*index*/ ) const { return {}; }
        /** @brief 미리보기 이미지를 공 모양(가운데 정사각을 원으로)으로 그리는 종류면 true 입니다(머티리얼 — 언리얼 · 유니티의 머티리얼 썸네일이 구인 것과 같은 자리). 기본은 비율을 지킨 사각이다. */
        virtual bool isImagePreviewRound() const { return false; }
        /**
         * @brief @p path 를 3D 로 렌더해 썸네일로 쓸 대상입니다(기본은 렌더하지 않음). 렌더가 끝나기 전과 그릴 것이 없는 에셋은 이미지 미리보기 · 종류 그림이 그 자리를 채운다.
         * @details 언리얼의 `UThumbnailRenderer`(머티리얼 · 스태틱 메시 · 블루프린트) 자리다. 보이는 카드마다 부르므로 디스크를 열지 않는다.
         */
        virtual EditorThumbnailSubject findThumbnailSubject( string_view /*path*/ ) const { return EditorThumbnailSubject::None; }
        /** @brief 전용 도구 패널이 없는 종류를 엽니다. 이 종류가 열기를 하지 않거나 열지 못했으면 false 입니다. */
        [[nodiscard]] virtual bool open( string_view relativePath ) const;
        /**
         * @brief 씬 뷰에 놓으면 그 자리에 만드는 종류면 true 입니다(프리팹 · 메시 · 텍스처). false 인 종류는 놓을 때 연다 — 뷰포트 고스트가 놓기 전에 그렇다고 알린다.
         * @details 언리얼의 `UActorFactory` 가 있는 에셋만 뷰포트에 놓이고 나머지는 놓을 수 없다고 표시하는 것과 같다. 위치를 몰라 원점에 놓는 일은 없다.
         */
        [[nodiscard]] virtual bool canPlaceInViewport() const { return false; }
        /**
         * @brief @p pose(자리 · 놓기 전에 고른 회전)로 이 종류의 오브젝트를 만들고 되돌리기 · 선택을 기록합니다. `canPlaceInViewport` 가 true 인 종류만 불린다. 자리는 부른 쪽이 표면에서 구한다.
         * @details 기본 구현은 오류를 남긴다 — 놓을 수 있다고 하고 구현하지 않은 종류가 조용히 아무것도 하지 않게 두지 않는다.
         */
        virtual void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose ) const;
    };

    /** @brief `EditorThumbnailActions` 가 썸네일 이미지를 얻는 곳입니다. */
    ENUM()
    enum class EditorThumbnailImage : uint8
    {
        None,         ///< 이미지가 없다 — 종류 그림(`drawThumbnail`)이나 종류 아이콘을 그린다
        ColorTexture, ///< 이 에셋이 처음 적은 텍스처를 그대로 그린다(스프라이트 클립의 시트 · 타일 세트의 아틀라스)
        MaterialBall, ///< 머티리얼이 기본색 칸(`MaterialStandardProperties` 의 `_albedoMap` · `_baseColorMap`)에 적은 텍스처를 공 모양으로 그린다
    };

    /** @brief 썸네일만 정하는 종류의 동작입니다(오디오 · 머티리얼 · 셰이더 · 스프라이트 클립 · 타일 세트). 그리기 함수와 이미지 고르기 가운데 필요한 것만 준다. 나머지 동작은 일반 동작으로 넘어간다. */
    class SW_EDITOR_API EditorThumbnailActions final : public IEditorAssetTypeActions
    {
    public:
        using DrawFunction = bool ( * )( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition );

        /** @param pfnDraw 이미지가 없을 때의 종류 그림입니다. nullptr 이면 종류 아이콘으로 넘어간다. */
        explicit EditorThumbnailActions( DrawFunction pfnDraw, EditorThumbnailImage image = EditorThumbnailImage::None )
            : _pfnDraw{ pfnDraw }
            , _image{ image }
        {
        }

        bool drawThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition ) const override { return _pfnDraw != nullptr && _pfnDraw( pDrawList, minPosition, maxPosition ); }
        /** @brief `EditorThumbnailImage` 가 정한 텍스처의 미리보기 경로입니다. 이 파일이 그 텍스처를 적지 않았으면 `_base` 로 이은 부모를 따라가고, 거기에도 없으면 빈 글입니다. */
        string findImagePreviewPath( string_view path, const EditorAssetIndex& index ) const override;
        bool   isImagePreviewRound() const override { return _image == EditorThumbnailImage::MaterialBall; }
        /** @brief 머티리얼만 구로 렌더합니다. */
        EditorThumbnailSubject findThumbnailSubject( string_view /*path*/ ) const override { return _image == EditorThumbnailImage::MaterialBall ? EditorThumbnailSubject::Material : EditorThumbnailSubject::None; }

    private:
        DrawFunction         _pfnDraw;
        EditorThumbnailImage _image;
    };
} // namespace sw::editor
