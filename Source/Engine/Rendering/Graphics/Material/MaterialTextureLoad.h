/**
 * @file MaterialTextureLoad.h
 * @brief 머티리얼 텍스처 칸 하나의 비동기 로드입니다. `Material` 의 칸과 `MaterialInstance` 의 덮어쓰기가 함께 씁니다.
 */
#pragma once
#include "Core/Container/string.h"

#include "Engine/Rendering/Graphics/Texture/TextureLoadOperation.h"

namespace sw
{
    class Texture2D;
    class TextureCache;

    /**
     * @class MaterialTextureLoad
     * @brief 마지막으로 맞춘 경로와 그 텍스처의 로드 핸들입니다.
     * @details 읽지 못해도 경로는 남아, 같은 경로를 매 프레임 다시 요청하지 않는다. 다시 시도하려면 `reset` 으로 경로까지 비운다.
     *          실패 뒤에 그릴 것은 여기서 정하지 않는다. 머티리얼은 누락 체커를 빌리고 인스턴스는 부모의 텍스처로 돌아가므로, 실패를 결과로 돌려준다(`takeFailure`).
     */
    class MaterialTextureLoad
    {
    public:
        /**
         * @brief @p assetPath 가 마지막으로 맞춘 경로와 다르면 쥔 로드를 놓고 새로 요청합니다(빈 경로면 놓기만 한다). 바뀌었으면 true 입니다.
         * @details 게임 스레드가 디스크를 기다리지 않게 워커가 읽는다. 요청이 곧바로 번호를 주고, 업로드가 끝나면 같은 번호를 진짜 텍스처로 다시 묶는다(언리얼도 스트리밍이
         *          끝날 때까지 낮은 밉 · 기본 텍스처를 그린다).
         */
        bool request( TextureCache& textures, string_view assetPath );
        /** @brief 로드를 놓고 경로를 비웁니다. 같은 경로도 다음 `request` 가 다시 요청합니다. */
        void reset();
        /** @brief 로드가 실패했으면 놓고(경로는 남긴다) 이유를 돌려줍니다. 실패하지 않았으면 비어 있습니다. */
        [[nodiscard]] optional<string> takeFailure();

        /** @brief 로드를 쥐었으면 true 입니다(읽는 중 · 준비됨 · 아직 꺼내지 않은 실패). */
        bool isRequested() const { return _load.isValid(); }
        /** @brief 아직 읽거나 올리는 중이면 true 입니다. */
        bool isLoading() const { return _load.isLoading(); }
        /** @brief 색 공간 알림을 기다리는 렌더 타깃이면 true 입니다(`Texture2D::isAwaitingColorSpace`). 알림이 오면 표시 신호 표지를 다시 정해 담는다. */
        bool isAwaitingColorSpace() const;
        /** @brief 쥔 텍스처입니다(읽는 중이어도 객체는 있다). 로드가 없거나 실패했으면 nullptr 입니다. */
        const Texture2D* findTexture() const;
        /** @brief 셰이더에 넘길 bindless 번호입니다(`TextureLoadOperation::getStableSRV`). 로드나 예약한 번호가 없으면 kInvalidDescriptorIndex 입니다. */
        RHITextureSRVIndex getStableSRV() const;

    private:
        string        _path{}; ///< 마지막으로 맞춘 경로
        TextureHandle _load{}; ///< 준비되면 텍스처의 참조를 쥔다
    };
} // namespace sw
