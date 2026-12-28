/**
 * @file RuleViewBinding.h
 * @brief 뷰 하나가 쓰는 규칙 → 뷰 표(`RuleViewCatalog`)와 그 표의 모델을 한 벌로 듭니다. 표가 다시 읽히면 새 판으로 옮기고 모델을 다시 미리 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/RuleViewCatalog.h"

namespace sw
{
    /**
     * @class RuleViewBinding
     * @brief 표를 열고(`open`), 프레임마다 다시 읽힌 판을 따라갑니다(`follow`). 게임 스레드에서만 바꾸고 읽기(`findViews`)는 병렬 틱에서도 됩니다.
     * @details 모델은 워커가 미리 읽는다 — 처음 짓는 건물 · 유닛이 게임 스레드에서 디스크를 기다리지 않게 한다. 집합이 핸들을 쥐어 뷰의 `MeshComponent` 가 같은 로드를 받는다.
     *          읽지 못한 모델은 메시 캐시가 경로마다 한 번 경고한다.
     */
    class SW_KIT_BASE_CLIENT_API RuleViewBinding
    {
    public:
        /** @brief 표를 읽어 묶고 모델을 미리 읽게 합니다. 읽지 못하면 @p pOwnerName 을 적은 오류를 남기고 nullptr 입니다. */
        [[nodiscard]] const RuleViewCatalog* open( const AssetRef<RuleViewCatalog>& path, const utf8* pOwnerName );
        /** @brief 표가 다시 읽혔으면 새 판에 묶고 모델을 다시 미리 읽게 한 뒤 @p rebuild() 를 부릅니다(세운 모습을 걷는 자리). */
        template <typename TRebuild>
        void follow( const TRebuild& rebuild )
        {
            _views.relink( [this, &rebuild]( const RuleViewCatalog& views )
            {
                requestModels( views );
                rebuild();
            } );
        }
        /** @brief 묶인 표입니다. 열지 않았으면 nullptr 입니다. */
        [[nodiscard]] const RuleViewCatalog* findViews() const { return _views.findBound(); }
        /** @brief 쥔 모델을 놓습니다(플레이 끝). 표는 다음 `open` 까지 쥔다. */
        void releaseModels() { _models.clear(); }

    private:
        void requestModels( const RuleViewCatalog& views );

    private:
        SharedAssetBinding<RuleViewCatalog> _views;
        AssetReadySet                       _models;
    };
} // namespace sw
