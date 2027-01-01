/**
 * @file CookDataValidator.h
 * @brief 다른 에셋(씬)을 읽어야 볼 수 있는 데이터 파일 검사의 쿠킹 등록 목록입니다. 개발 전용 소스라 배포 구성은 짓지 않는다.
 * @details 쿠커(DevTools)는 GameFramework 형식을 읽지 못해 그 파일을 아는 개발 모듈이 검사를 올린다(`RenderFeatureSource` 와 같은 까닭). 그 목록은 배포 파이프라인이 그리지 못하는 기능이
 *          있을 때만 파일을 읽고 결과도 렌더 기능이라, 늘 도는 참 · 거짓 검사를 실을 수 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/CoreFwd.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    /** @struct CookDataValidator @brief 확장자 하나의 데이터 파일을 쿠킹 때 보는 검사 하나와 그 목록입니다. 항목은 올린 모듈이 소유합니다. */
    struct SW_DEV_TOOLS_API CookDataValidator
    {
        /** @brief `SW_STATIC_REGISTRATION` 이 두는 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<CookDataValidator>;

        /** @brief 에셋 @p assetID 를 읽어 봅니다. 읽지 못하거나 틀리면 이유를 남기고 false 입니다. */
        using ValidateFunction = bool ( * )( string_view assetID );

        const utf8*      _pName{ nullptr }; ///< 검사 이름(로그 · 테스트)
        string_view      _extension{};      ///< 이 검사가 읽는 원본 확장자(`.worlds.xml`)
        ValidateFunction _pValidate{ nullptr };

        static constexpr const utf8* kEntryType = "Cook data validator";

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _extension.empty() == false && _pValidate != nullptr; }
        /** @brief 등록 목록입니다(이름 순 — 도는 차례가 모듈 로드 순서에 달리지 않게). */
        static RegistrationList<const CookDataValidator>& getEntries();
        /**
         * @brief 올라온 검사마다 @p contentRoot 의 그 확장자 원본을 봅니다. 쿠킹 세션 밖에서 부릅니다.
         * @param pReachedAsset 있으면 그 안의 원본만 본다(팩이 담는 것). 없으면 모두 본다.
         * @return 훑지 못했거나 하나라도 틀리면 false 입니다. 틀린 것은 모두 알린다.
         */
        [[nodiscard]] static bool validateSources( const AbsolutePath& contentRoot, const unordered_set<string>* pReachedAsset );
    };
} // namespace sw
