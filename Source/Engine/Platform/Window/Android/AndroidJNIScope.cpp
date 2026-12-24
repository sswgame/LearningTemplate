#include "pch.h"

#include "Engine/Platform/Window/Android/AndroidJNIScope.h"

#include "Engine/Platform/Window/Android/AndroidJNIString.h"
#include "Engine/Platform/Window/Android/AndroidWindow.h"

#include <android_native_app_glue.h>
#include <pthread.h>

namespace sw
{
    namespace
    {
        struct AndroidJNIScopeInternal
        {
            static constexpr jint kLocalReferenceCapacity = 16;

            static pthread_key_t        s_detachKey;
            static pthread_once_t       s_detachKeyOnce;
            static AndroidJNIClassTable s_classTable; ///< `cacheClassTable` 이 android_main 스레드에서 한 번 채우고, 그 뒤로는 읽기만 한다

            /** @brief 우리가 붙인 스레드가 끝날 때 뗀다(값은 그 JavaVM). 붙지 않은 채 끝나는 네이티브 스레드는 ART 가 멈춘다. */
            static void detachOnThreadExit( void* pVM ) { static_cast<JavaVM*>( pVM )->DetachCurrentThread(); }
            static void createDetachKey() { (void)pthread_key_create( &s_detachKey, &detachOnThreadExit ); }

            /** @brief 지금 스레드의 JNIEnv 입니다. 붙지 않았으면 붙이고 스레드 끝에서 떼도록 적는다 — Java 가 만든 스레드(UI)는 그대로 쓴다. */
            static JNIEnv* acquireEnv( JavaVM* pVM )
            {
                JNIEnv*    pEnv   = nullptr;
                const jint status = pVM->GetEnv( reinterpret_cast<void**>( &pEnv ), JNI_VERSION_1_6 );
                if ( status == JNI_OK )
                    return pEnv;
                if ( status != JNI_EDETACHED || pVM->AttachCurrentThread( &pEnv, nullptr ) != JNI_OK )
                    return nullptr;
                (void)pthread_once( &s_detachKeyOnce, &createDetachKey );
                (void)pthread_setspecific( s_detachKey, pVM );
                return pEnv;
            }
        };

        pthread_key_t        AndroidJNIScopeInternal::s_detachKey     = 0;
        pthread_once_t       AndroidJNIScopeInternal::s_detachKeyOnce = PTHREAD_ONCE_INIT;
        AndroidJNIClassTable AndroidJNIScopeInternal::s_classTable    = {};
    } // namespace

    AndroidJNIScope::AndroidJNIScope()
        : _pEnv{ nullptr }
        , _activity{ nullptr }
        , _bHadException{ 0 }
        , _reserved{ 0 }
    {
        android_app* const pApp = AndroidWindow::getApplication();
        if ( pApp == nullptr || pApp->activity == nullptr )
            return;
        JNIEnv* const pEnv = AndroidJNIScopeInternal::acquireEnv( pApp->activity->vm );
        if ( pEnv == nullptr )
            return;
        if ( pEnv->PushLocalFrame( AndroidJNIScopeInternal::kLocalReferenceCapacity ) != JNI_OK )
        {
            // 실패는 OutOfMemoryError 를 걸어 둔다. 지우지 않으면 이 스레드의 다음 JNI 호출이 예외 위에서 돈다.
            // 출처: https://docs.oracle.com/en/java/javase/17/docs/specs/jni/functions.html#pushlocalframe
            pEnv->ExceptionClear();
            return;
        }
        _pEnv     = pEnv;
        _activity = pApp->activity->clazz;
    }

    AndroidJNIScope::~AndroidJNIScope()
    {
        if ( _pEnv == nullptr )
            return;
        (void)takeException();
        (void)_pEnv->PopLocalFrame( nullptr );
    }

    bool AndroidJNIScope::takeException() const
    {
        if ( _pEnv == nullptr || _pEnv->ExceptionCheck() == JNI_FALSE )
            return false;
        _pEnv->ExceptionDescribe(); // logcat 에 Java 스택을 남긴다
        _pEnv->ExceptionClear();
        _bHadException = 1;
        return true;
    }

    jclass AndroidJNIScope::findClass( const utf8* pSlashName ) const
    {
        if ( _pEnv == nullptr )
            return nullptr;
        const jclass found = _pEnv->FindClass( pSlashName );
        return takeException() ? nullptr : found;
    }

    void AndroidJNIScope::cacheClassTable()
    {
        AndroidJNIClassTable& table = AndroidJNIScopeInternal::s_classTable;
        const AndroidJNIScope jni;
        if ( table._context != nullptr || jni.isValid() == false )
            return;
        const auto findGlobal = [&jni]( const utf8* pSlashName )
        {
            const jclass local = jni.findClass( pSlashName );
            return local != nullptr ? static_cast<jclass>( jni.getEnv()->NewGlobalRef( local ) ) : nullptr;
        };
        table._context                 = findGlobal( "android/content/Context" );
        table._contextGetSystemService = jni.getMethod( table._context, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;" );
        table._inputDevice             = findGlobal( "android/view/InputDevice" );
        table._inputDeviceGetDeviceIds = jni.getStaticMethod( table._inputDevice, "getDeviceIds", "()[I" );
        table._inputDeviceGetDevice    = jni.getStaticMethod( table._inputDevice, "getDevice", "(I)Landroid/view/InputDevice;" );
        table._inputDeviceGetSources   = jni.getMethod( table._inputDevice, "getSources", "()I" );
        table._contextGetPackageName   = jni.getMethod( table._context, "getPackageName", "()Ljava/lang/String;" );
        // 인터페이스 · 시스템 클래스의 메서드 ID 만 쥔다. getDefaultDisplay 는 API 30 에서 폐기됐지만 최소 API 29 에 대체(`Context.getDisplay`)가 없다.
        // https://developer.android.com/reference/android/view/Display#getRotation()
        table._windowManagerGetDefaultDisplay      = jni.getMethod( jni.findClass( "android/view/WindowManager" ), "getDefaultDisplay", "()Landroid/view/Display;" );
        table._displayGetRotation                  = jni.getMethod( jni.findClass( "android/view/Display" ), "getRotation", "()I" );
        table._keyEvent                            = findGlobal( "android/view/KeyEvent" );
        table._keyEventConstruct                   = jni.getMethod( table._keyEvent, "<init>", "(JJIIIIIIII)V" );
        table._keyEventGetUnicodeChar              = jni.getMethod( table._keyEvent, "getUnicodeChar", "(I)I" );
        table._powerManager                        = findGlobal( "android/os/PowerManager" );
        table._powerManagerGetCurrentThermalStatus = jni.getMethod( table._powerManager, "getCurrentThermalStatus", "()I" ); // API 29 — 최소 API 와 같다
        if ( jni.hadException() )
            SW_LOG_ERROR_ID( "AndroidJNIScope.ClassTableIncomplete", "Android: looking up the JNI class table threw (logcat has the Java exception) - the calls whose IDs are missing do nothing" );
    }

    const AndroidJNIClassTable& AndroidJNIScope::getClassTable()
    {
        return AndroidJNIScopeInternal::s_classTable;
    }

    jobject AndroidJNIScope::getSystemService( const utf8* pServiceName ) const
    {
        const jstring name = newString( pServiceName );
        return name != nullptr ? callObject( _activity, AndroidJNIScopeInternal::s_classTable._contextGetSystemService, name ) : nullptr;
    }

    jclass AndroidJNIScope::loadAppClass( const utf8* pDottedName ) const
    {
        const jmethodID getClassLoader = getMethod( getObjectClass( _activity ), "getClassLoader", "()Ljava/lang/ClassLoader;" );
        const jobject   loader         = callObject( _activity, getClassLoader );
        const jmethodID loadClass      = getMethod( findClass( "java/lang/ClassLoader" ), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;" );
        const jstring   name           = loader != nullptr && loadClass != nullptr ? newString( pDottedName ) : nullptr;
        return name != nullptr ? static_cast<jclass>( callObject( loader, loadClass, name ) ) : nullptr;
    }

    jclass AndroidJNIScope::getObjectClass( jobject object ) const
    {
        return _pEnv != nullptr && object != nullptr ? _pEnv->GetObjectClass( object ) : nullptr;
    }

    jmethodID AndroidJNIScope::getMethod( jclass classObject, const utf8* pName, const utf8* pSignature ) const
    {
        if ( _pEnv == nullptr || classObject == nullptr )
            return nullptr;
        const jmethodID method = _pEnv->GetMethodID( classObject, pName, pSignature );
        return takeException() ? nullptr : method;
    }

    jmethodID AndroidJNIScope::getStaticMethod( jclass classObject, const utf8* pName, const utf8* pSignature ) const
    {
        if ( _pEnv == nullptr || classObject == nullptr )
            return nullptr;
        const jmethodID method = _pEnv->GetStaticMethodID( classObject, pName, pSignature );
        return takeException() ? nullptr : method;
    }

    jstring AndroidJNIScope::newString( string_view text ) const
    {
        if ( _pEnv == nullptr )
            return nullptr;
        const jstring result = AndroidJNIString::toJava( _pEnv, text );
        return takeException() ? nullptr : result;
    }
} // namespace sw
