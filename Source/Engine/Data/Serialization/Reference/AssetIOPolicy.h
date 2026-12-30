/**
 * @file AssetIOPolicy.h
 * @brief 에셋 읽기 · 저장이 쓰는 설정의 사본입니다 — 데이터 상속 사슬의 깊이 상한과 저장이 쓰는 정체성 규칙.
 * @details 설정 파일(`EngineConfig`)과 규칙 파일(`Config/Dev/AssetIdentity.json`)은 위층이 읽고, 직렬화 층은 여기 놓인 사본만 본다. 상속(`Inherit`) · 합치기(`Compose`) · 현지화 저장이 함께 읽으므로
 *          합성 기록(`AssetComposition`)이 아니라 그 아래 층에 둔다. 주인은 코어 범위의 콘텐츠 루트(`ContentRootSubsystem`)이고 엔진 코드는 `engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>()` 로 닿는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    struct AssetIdentityRules;

    /**
     * @class AssetIOPolicy
     * @brief 읽기 · 저장 정책의 사본입니다. 넣는 쪽은 게임 스레드, 읽는 쪽은 로드 워커라 잠금으로 지킵니다.
     */
    class SW_API AssetIOPolicy
    {
    public:
        AssetIOPolicy();
        ~AssetIOPolicy();
        AssetIOPolicy( const AssetIOPolicy& )            = delete;
        AssetIOPolicy& operator=( const AssetIOPolicy& ) = delete;

        /**
         * @brief 데이터 상속 사슬의 깊이 상한 사본을 바꿉니다(`EngineConfig::_dataInheritanceMaxDepth`). 게임 스레드만 부른다 — 에셋 매니저가 기동과 설정 다시 읽기 알림에서 뜬다.
         * @details 로드 워커는 설정을 직접 읽지 않는다(제자리 덮기의 울타리는 렌더 스레드만 기다린다). 읽기마다 이 사본을 싣는다(`DataInheritanceAssetSource`).
         */
        void setInheritanceMaxDepth( uint32 maxDepth );
        /** @brief 데이터 상속 사슬의 깊이 상한 사본입니다. 아직 뜨지 않았으면 없음이고, 읽는 쪽은 오류로 진다(`DataInheritance.NoDepthLimit`). */
        [[nodiscard]] optional<uint32> findInheritanceMaxDepth() const;
        /**
         * @brief 저장이 쓰는 정체성 규칙의 사본을 둡니다. 소스 트리 기동이 규칙 파일을 읽은 직후 한 번 넣는다(`EngineDefaultAssetsSubsystem`).
         * @details 규칙 파일은 에셋 층이 읽고(`AssetIdentityProjectRules`) 이 층은 설정을 모른다. 깊이 상한(`setInheritanceMaxDepth`)과 같은 길이다.
         */
        void setIdentityRules( const AssetIdentityRules& rules );
        /**
         * @brief 글 @p text 를 디스크 @p absPath 에 씁니다. 새 파일은 새 GUID 의 `.meta` 를 함께 받는다(`AssetIdentityRules::writeAssetText`).
         * @return 쓰지 못했거나 규칙이 없으면(패키지 · 기동 전) 오류를 남기고 false 입니다. 정체성 없이 쓰지 않는다.
         */
        [[nodiscard]] bool writeAssetText( const AbsolutePath& absPath, string_view text ) const;

    private:
        mutable mutex                                        _mutex;
        optional<uint32> _inheritanceMaxDepth                SW_GUARDED_BY( _mutex ); ///< 데이터 상속 깊이 상한 사본(`setInheritanceMaxDepth`)
        shared_ptr<const AssetIdentityRules> _pIdentityRules SW_GUARDED_BY( _mutex ); ///< 저장이 쓰는 정체성 규칙(`setIdentityRules`). 비면 쓰지 않는다

        SW_SUBSYSTEM_SLOT( AssetIOPolicy, Required, HostOnly );
    };
} // namespace sw
