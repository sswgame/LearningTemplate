/**
 * @file EngineDefaultSettings.h
 * @brief 기동이 한 번 읽어 칸에 거는 설정의 등록자와 칸입니다 — 엔진 기본 에셋 칸의 파일(`EngineDefaultSettings`)과 고정 자리의 파일(`EngineStartupSettings`).
 * @details 읽고 내주는 쪽은 기동 단계 `EngineDefaultAssetsSubsystem`(에셋 층)이다(`getSettings<칸>()`). 칸은 설정 층에 두어 그보다 아래 층도 자기 값을 등록한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

namespace sw
{
    class EngineDefaultAssetsSubsystem;
    struct EngineDefaultAssets;

    /**
     * @struct EngineDefaultSettingsAutoRegister
     * @brief 기동이 읽는 설정 형식 하나의 정적 등록자입니다(`EngineSettingsSlot` 이 형식마다 하나 만든다).
     * @details 값을 처음 부르는 곳이 디스크를 읽으면 안 되는 렌더 스레드 패킷 · 워커일 수 있어 지연 로드를 두지 않는다. 호스트 이미지의 등록자는 `EngineDefaultAssetsSubsystem::initializeSubsystem`
     *          (게임 스레드)이 사슬에서 걷어 읽고 칸에 건다. 기동 뒤 올리는 모듈의 등록자는 모듈을 올릴 때 다른 등록자 머리와 함께 걷혀(`engine::ModuleAutoRegisterHeads::_pDefaultSettings`)
     *          같은 길로 읽히고, 모듈을 내리기 전에 떨어진다. 엔진을 링크하는 실행(App · Server · 부하 봇)은 모두 이 기동을 지나고, 단위 테스트 · 쿠킹 · 임포트도 그 안의 헤드리스 작업이다.
     *          값은 서브시스템이 소유하고 칸은 가리키기만 한다.
     */
    struct SW_API EngineDefaultSettingsAutoRegister
    {
        /** @brief 설정 형식 하나의 값을 거는 대상입니다. */
        using Target = Subscription::Target<const void, Subscription::Capacity::Single>;
        /** @brief 값을 읽어 그 소유를 돌려줍니다. 못 읽으면(까닭은 읽기가 남긴다) nullptr 입니다. */
        using LoadFunction = shared_ptr<const void> ( * )( const EngineDefaultAssets& defaultAssets );
        /** @brief 이 프로세스가 그 값을 쓰면 true 입니다. 쓰지 않는 프로세스는 읽지 않고 칸을 비워 두므로, 거기서 값을 부르면 멈춘다. */
        using NeededFunction = bool ( * )();

        Target&                                  _target; ///< 형식의 칸(`EngineSettingsSlot::requireValue` 가 읽는다)
        LoadFunction                             _pLoad;
        NeededFunction                           _pIsNeeded; ///< nullptr 이면 모든 프로세스가 읽는다
        const EngineDefaultSettingsAutoRegister* _pNext;

        EngineDefaultSettingsAutoRegister( Target& target, LoadFunction pLoad, NeededFunction pIsNeeded ) noexcept; // 사슬에 다는 일뿐이다(정적 초기화 계약)
        EngineDefaultSettingsAutoRegister( const EngineDefaultSettingsAutoRegister& )            = delete;
        EngineDefaultSettingsAutoRegister& operator=( const EngineDefaultSettingsAutoRegister& ) = delete;

        /** @brief @p defaultAssets 의 경로 칸 @p pPath 입니다. 헤더의 템플릿이 `EngineDefaultAssets` 의 정의 없이 칸을 읽는 자리다. */
        static const DataPath& resolvePath( const EngineDefaultAssets& defaultAssets, DataPath EngineDefaultAssets::* pPath );
        /** @brief 이 프로세스의 프로젝트 뿌리(`ProcessRoots::_project`)입니다. 헤더의 템플릿이 `ProcessRoots` 를 include 하지 않고 읽는 자리다. */
        static const AbsolutePath& getProjectRoot();
        /** @brief 소스 트리에서 도는 프로세스면 true 입니다. 개발 정책 파일(`Config/Dev`)은 소스 트리에만 있어 그 밖에서는 읽지 않는다. */
        static bool isSourceTree();
        /**
         * @brief @p target 에 걸린 값입니다. 비었으면(기동이 읽기 전 · 읽지 않는 프로세스) 배포에서도 멈춥니다. @p pReader 는 멈춤 글에 남길 부른 쪽입니다.
         * @details 모든 칸의 읽기가 이 한 곳을 지난다. 따로 두면 한쪽이 단언(배포에서는 로그뿐)으로 남아 널을 역참조한다.
         */
        [[nodiscard]] static const void* requireLoaded( const Target& target, const utf8* pReader );

        /** @brief 아직 아무도 걷지 않은 등록자 사슬입니다(Engine 이미지가 가진다). 걷은 쪽이 비운다. */
        static RegistrationChain<const EngineDefaultSettingsAutoRegister>& getChain();
    };

    /**
     * @class EngineSettingsSlot
     * @brief 기동이 한 번 읽어 두는 설정 형식 @p T 의 칸 하나입니다. @p kLoad 가 값을 읽고, @p kIsNeeded 가 false 인 프로세스는 읽지 않는다(거기서 값을 부르면 멈춘다).
     * @details 직접 쓰지 않고 읽는 자리에 따라 별칭으로 쓴다 — 엔진 기본 에셋 칸의 파일은 `EngineDefaultSettings`, 고정 자리의 파일은 `EngineStartupSettings`.
     *          값은 주인 `EngineDefaultAssetsSubsystem::getSettings<칸>()` 만 내준다(칸 자신은 어디서나 부르는 읽기를 두지 않는다).
     *          읽기가 등록자를 쓰므로 값을 얻는 형식은 등록도 함께 생긴다(등록 없이 값을 얻는 길이 없다). 처음 부르는 곳이 워커 · 렌더 스레드일 수 있어 지연 로드를 두지 않는다
     *          (언리얼이 `FEngineLoop::PreInit` 에서 설정 파일을 읽어 두고 런타임은 메모리만 보는 자리와 같다).
     */
    template <typename T, shared_ptr<const void> ( *kLoad )( const EngineDefaultAssets& ), bool ( *kIsNeeded )()>
    class EngineSettingsSlot final
    {
    public:
        /** @brief 칸의 값 형식입니다(`EngineDefaultAssetsSubsystem::getSettings` 의 반환 형식). */
        using Value = T;

        EngineSettingsSlot() = delete;

    private:
        friend class EngineDefaultAssetsSubsystem;

        /** @brief 기동이 읽어 둔 값입니다. 읽기 전이면 폴백 없이 멈춘다(`requireLoaded`). */
        static const T& requireValue()
        {
            // 등록자를 런타임에 읽는다. 템플릿 정적 멤버는 쓰는 곳이 없으면 생기지 않고, 링커가 쓰지 않는 것을 버린다.
            return *static_cast<const T*>( EngineDefaultSettingsAutoRegister::requireLoaded( _s_autoRegister._target, SW_FUNCTION_SIGNATURE ) );
        }

        static SW_DEFINE_SUBSCRIPTION_TARGET( getTarget, const void, "EngineSettingsSlot" )

            static const EngineDefaultSettingsAutoRegister _s_autoRegister;
    };

    template <typename T, shared_ptr<const void> ( *kLoad )( const EngineDefaultAssets& ), bool ( *kIsNeeded )()>
    const EngineDefaultSettingsAutoRegister EngineSettingsSlot<T, kLoad, kIsNeeded>::_s_autoRegister{ getTarget(), kLoad, kIsNeeded };

    /** @brief `EngineDefaultSettings` 의 읽기 함수입니다 — 엔진 기본 에셋의 칸 @p kPath 가 가리키는 파일을 `T::loadFromAsset` 으로 읽는다. */
    template <typename T, DataPath EngineDefaultAssets::* kPath>
    struct DefaultAssetSettingsLoader final
    {
        static shared_ptr<const void> load( const EngineDefaultAssets& defaultAssets )
        {
            shared_ptr<T> pLoaded = make_shared<T>();
            if ( pLoaded->loadFromAsset( AssetID{ EngineDefaultSettingsAutoRegister::resolvePath( defaultAssets, kPath ).get() } ) == false )
                return nullptr;
            return pLoaded;
        }
    };

    /**
     * @brief 엔진 기본 설정 형식 @p T 의 기본값 칸입니다. 값은 `EngineDefaultAssets` 의 칸 @p kPath 가 가리키는 파일이다.
     * @details 형식의 .cpp 가 `const T& T::getLoaded( const EngineDefaultAssetsSubsystem& startup ) { return startup.getSettings<EngineDefaultSettings<T, &EngineDefaultAssets::_x>>(); }` 로 쓴다. `T` 는 `[[nodiscard]] bool loadFromAsset( const AssetID& )` 를 둔다.
     *          언리얼 `UDeveloperSettings` 가 기동 때 설정 파일로 CDO 를 채우고 런타임은 CDO 만 읽는 자리와 같다. 형식이 이미 `ReflectedXMLAsset` 을 물려받아(다중 상속 금지) CRTP 바탕 대신 칸 형식으로 둔다.
     */
    template <typename T, DataPath EngineDefaultAssets::* kPath>
    using EngineDefaultSettings = EngineSettingsSlot<T, &DefaultAssetSettingsLoader<T, kPath>::load, nullptr>;

    /** @brief `EngineStartupSettings` 의 읽기 함수입니다 — 엔진 기본 에셋을 보지 않고 @p kLoad 를 부른다. */
    template <typename T, shared_ptr<const T> ( *kLoad )()>
    struct StartupSettingsLoader final
    {
        static shared_ptr<const void> load( const EngineDefaultAssets& /*defaultAssets*/ )
        {
            return kLoad();
        }
    };

    /**
     * @brief 기동이 한 번 읽어 두는 프로세스 설정 형식 @p T 의 칸입니다. 값은 @p kLoad 가 읽는다(엔진 기본 에셋의 칸이 아닌 고정 자리 — 프로젝트 `Config/Dev` · 엔진 에셋 상수 경로).
     * @details 형식의 .cpp 가 `getSettings<EngineStartupSettings<T, &XInternal::load>>()` 를 부른다. 템플릿 인자가 그 .cpp 안의 함수라 다른 TU 가 부르면 다른 칸이 생기므로,
     *          이 칸은 그 .cpp 한 곳에서만 쓴다. @p kIsNeeded 가 false 인 프로세스(패키지 · 클라이언트)는 읽지 않는다(빈 표로 대신하지 않는다).
     */
    template <typename T, shared_ptr<const T> ( *kLoad )(), bool ( *kIsNeeded )() = nullptr>
    using EngineStartupSettings = EngineSettingsSlot<T, &StartupSettingsLoader<T, kLoad>::load, kIsNeeded>;

    /**
     * @struct ProjectDevSettingsLoader
     * @brief 프로젝트 개발 정책 파일(`Config/Dev`) 형식 @p T 를 프로젝트 뿌리에서 읽는 `EngineStartupSettings` 의 읽기 함수입니다. `T` 는 `[[nodiscard]] bool load( const AbsolutePath& projectRoot )` 를 둔다.
     * @details 못 읽으면 nullptr 이고 까닭은 `T::load` 가 남긴다. 정책 파일 형식마다 .cpp 에 같은 읽기 · 소스 트리 판정을 두지 않는다.
     */
    template <typename T>
    struct ProjectDevSettingsLoader final
    {
        static shared_ptr<const T> load()
        {
            shared_ptr<T> pLoaded = make_shared<T>();
            if ( pLoaded->load( EngineDefaultSettingsAutoRegister::getProjectRoot() ) == false )
                return nullptr;
            return pLoaded;
        }
        /** @brief 템플릿 인자로 쓰는 판정입니다. 내보낸 함수(`isSourceTree`)의 주소는 다른 모듈에서 상수가 아니라(dllimport) 이 인라인 함수를 거친다. */
        static bool isNeeded() { return EngineDefaultSettingsAutoRegister::isSourceTree(); }
    };

    /** @brief 소스 트리 프로세스만 기동 때 읽는 프로젝트 개발 정책 파일 형식 @p T 의 칸입니다(`ProjectDevSettingsLoader`). */
    template <typename T>
    using ProjectDevSettings = EngineStartupSettings<T, &ProjectDevSettingsLoader<T>::load, &ProjectDevSettingsLoader<T>::isNeeded>;
} // namespace sw
