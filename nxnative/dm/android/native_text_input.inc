// Optional Java dialog for entering Fallout console commands.
static pthread_mutex_t native_text_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t native_text_cv = PTHREAD_COND_INITIALIZER;
static struct {
    jlong request;
    int active, done, accepted, capacity;
    char *out;
} native_text;

static void native_text_complete(JNIEnv *env, jclass klass, jlong request, jbyteArray text) {
    (void)klass;
    pthread_mutex_lock(&native_text_mu);
    if (native_text.active && !native_text.done && request == native_text.request) {
        if (text) {
            jsize length = (*env)->GetArrayLength(env, text);
            if (length < native_text.capacity) {
                (*env)->GetByteArrayRegion(env, text, 0, length, (jbyte *)native_text.out);
                native_text.out[length] = '\0';
                native_text.accepted = !jx(env);
            }
        }
        native_text.done = 1;
        pthread_cond_signal(&native_text_cv);
    }
    pthread_mutex_unlock(&native_text_mu);
}

static int native_text_request(JNIEnv *env, jlong request, const char *title, const char *hint,
                               const char *initial, int maximum, int byte_limit) {
    if ((*env)->PushLocalFrame(env, 8) < 0) { jx(env); return 0; }
    int sent = 0;
    jclass activity = (*env)->GetObjectClass(env, g_act->clazz);
    if (jx(env) || !activity) goto done;
    jmethodID get_loader = (*env)->GetMethodID(env, activity, "getClassLoader", "()Ljava/lang/ClassLoader;");
    if (jx(env) || !get_loader) goto done;
    jobject loader = (*env)->CallObjectMethod(env, g_act->clazz, get_loader);
    if (jx(env) || !loader) goto done;
    jclass loader_class = (*env)->GetObjectClass(env, loader);
    if (jx(env) || !loader_class) goto done;
    jmethodID load = (*env)->GetMethodID(env, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (jx(env) || !load) goto done;
    jstring name = (*env)->NewStringUTF(env, "org.nx2a.NativeTextInput");
    if (jx(env) || !name) goto done;
    jclass klass = (*env)->CallObjectMethod(env, loader, load, name);
    if (jx(env) || !klass) goto done;

    JNINativeMethod method = {"complete", "(J[B)V", (void *)native_text_complete};
    int registered = (*env)->RegisterNatives(env, klass, &method, 1);
    if (jx(env) || registered != JNI_OK) goto done;
    jmethodID show = (*env)->GetStaticMethodID(env, klass, "request",
            "(Landroid/app/Activity;JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;II)V");
    if (jx(env) || !show) goto done;
    jstring jtitle = (*env)->NewStringUTF(env, title);
    if (jx(env) || !jtitle) goto done;
    jstring jhint = (*env)->NewStringUTF(env, hint);
    if (jx(env) || !jhint) goto done;
    jstring jinitial = (*env)->NewStringUTF(env, initial);
    if (jx(env) || !jinitial) goto done;
    (*env)->CallStaticVoidMethod(env, klass, show, g_act->clazz, request,
                                 jtitle, jhint, jinitial, maximum, byte_limit);
    sent = !jx(env);
done:
    (*env)->PopLocalFrame(env, NULL);
    return sent;
}

static int native_text_input(const char *title, const char *hint, const char *initial,
                             int max_chars, char *out, int cap) {
    pthread_mutex_lock(&native_text_mu);
    if (native_text.active) { pthread_mutex_unlock(&native_text_mu); return 0; }
    native_text.active = 1;
    native_text.done = native_text.accepted = 0;
    native_text.out = out;
    native_text.capacity = cap;
    jlong request = ++native_text.request;
    pthread_mutex_unlock(&native_text_mu);

    JavaVM *vm = g_act->vm;
    JNIEnv *env;
    jint status = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    int sent = 0;
    if (status == JNI_OK || (status == JNI_EDETACHED && (*vm)->AttachCurrentThread(vm, &env, NULL) == JNI_OK)) {
        int limit = max_chars > 0 && max_chars < cap ? max_chars : cap - 1;
        pad_reset();
        sent = native_text_request(env, request, title, hint, initial, limit, cap - 1);
        if (status == JNI_EDETACHED) (*vm)->DetachCurrentThread(vm);
    }

    pthread_mutex_lock(&native_text_mu);
    while (sent && !native_text.done) pthread_cond_wait(&native_text_cv, &native_text_mu);
    int result = sent ? native_text.accepted : -1;
    native_text.active = 0;
    native_text.out = NULL;
    pthread_mutex_unlock(&native_text_mu);
    if (sent) pad_reset();
    return result;
}
