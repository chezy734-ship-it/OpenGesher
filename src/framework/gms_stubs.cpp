#include "opengesher/framework.h"

namespace og {

namespace {

ObjPtr make_completed_task(DalvikVM& vm, Value result) {
    auto task = vm.new_object("Lcom/google/android/gms/tasks/Task;");
    task->set_field("result", std::move(result));
    task->set_field("completed", Value::from_bool(true));
    task->set_field("successful", Value::from_bool(true));
    return task;
}

ObjPtr make_android_location(DalvikVM& vm, const GeoLocationInfo& geo) {
    auto loc = vm.new_object("Landroid/location/Location;");
    loc->set_field("lat", Value::from_double(geo.latitude));
    loc->set_field("lon", Value::from_double(geo.longitude));
    loc->set_field("acc", Value::from_float(geo.accuracy_m));
    loc->set_field("provider", Value::from_obj(vm.new_string(geo.provider)));
    return loc;
}

} // namespace

void register_gms_stubs_on_vm(DalvikVM& vm) {
    // ========================================================================
    // 1. GoogleApiAvailability & GooglePlayServicesUtil (microG-compatible)
    // ========================================================================
    vm.ensure_class("Lcom/google/android/gms/common/GoogleApiAvailability;");
    vm.register_native("Lcom/google/android/gms/common/GoogleApiAvailability;", "getInstance",
        "()Lcom/google/android/gms/common/GoogleApiAvailability;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/android/gms/common/GoogleApiAvailability;"));
        });
    vm.register_native("Lcom/google/android/gms/common/GoogleApiAvailability;", "isGooglePlayServicesAvailable", "",
        [](DalvikVM&, const std::vector<Value>&) {
            // 0 = SUCCESS when microG bridge is ON; 1 = SERVICE_MISSING when user turned it OFF
            return Value::from_int(HardwareBridge::settings().gms_enabled ? 0 : 1);
        });
    vm.register_native("Lcom/google/android/gms/common/GooglePlayServicesUtil;", "isGooglePlayServicesAvailable", "",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_int(HardwareBridge::settings().gms_enabled ? 0 : 1);
        });

    // ========================================================================
    // 2. Full GMS Tasks Engine (com.google.android.gms.tasks.Task & Tasks)
    // ========================================================================
    vm.ensure_class("Lcom/google/android/gms/tasks/Task;");
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "isComplete", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "isSuccessful", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "isCanceled", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "getResult", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("result") : Value::null_val();
        });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "getException", "()Ljava/lang/Exception;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnSuccessListener", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            // Listener is the last argument (supports (Listener) and (Executor/Activity, Listener))
            const Value& listener = a.back();
            if (listener.kind == ValKind::Object && listener.obj) {
                Value res = a[0].obj->get_field("result");
                v.invoke_method(listener.obj->class_desc, "onSuccess", "(Ljava/lang/Object;)V", {listener, res}, true);
            }
            return a[0];
        });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnCompleteListener", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const Value& listener = a.back();
            if (listener.kind == ValKind::Object && listener.obj) {
                v.invoke_method(listener.obj->class_desc, "onComplete",
                                "(Lcom/google/android/gms/tasks/Task;)V", {listener, a[0]}, true);
            }
            return a[0];
        });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnFailureListener", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });

    // continueWith must actually run the continuation: callers (Crashlytics) count a
    // CountDownLatch down inside it and wait for it, so a silent no-op times out.
    auto task_continue = [](DalvikVM& v, const std::vector<Value>& a, bool flatten) -> Value {
        if (a.size() < 2 || !a[0].obj) return Value::null_val();
        const Value& cont = a.back();
        if (cont.kind != ValKind::Object || !cont.obj) return a[0];
        auto r = v.invoke_method(cont.obj->class_desc, "then",
                                 "(Lcom/google/android/gms/tasks/Task;)Ljava/lang/Object;", {cont, a[0]}, true);
        if (v.has_exception()) (void)v.take_exception();
        if (flatten && r.obj && r.obj->class_desc == "Lcom/google/android/gms/tasks/Task;") return r;
        return Value::from_obj(make_completed_task(v, r));
    };
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "continueWith",
        "(Ljava/util/concurrent/Executor;Lcom/google/android/gms/tasks/Continuation;)Lcom/google/android/gms/tasks/Task;",
        [task_continue](DalvikVM& v, const std::vector<Value>& a) { return task_continue(v, a, false); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "continueWith", "",
        [task_continue](DalvikVM& v, const std::vector<Value>& a) { return task_continue(v, a, false); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "continueWithTask", "",
        [task_continue](DalvikVM& v, const std::vector<Value>& a) { return task_continue(v, a, true); });

    vm.register_native("Lcom/google/android/gms/tasks/Tasks;", "forResult", "(Ljava/lang/Object;)Lcom/google/android/gms/tasks/Task;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(make_completed_task(v, a.empty() ? Value::null_val() : a[0]));
        });
    vm.register_native("Lcom/google/android/gms/tasks/Tasks;", "await", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("result") : Value::null_val();
        });

    // ========================================================================
    // 3. Fused Location Provider & android.location.Location
    // ========================================================================
    vm.ensure_class("Landroid/location/Location;");
    vm.register_native("Landroid/location/Location;", "<init>", "(Ljava/lang/String;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("provider", a[1]);
            return Value::null_val();
        });
    vm.register_native("Landroid/location/Location;", "getLatitude", "()D",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("lat") : Value::from_double(31.7683);
        });
    vm.register_native("Landroid/location/Location;", "getLongitude", "()D",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("lon") : Value::from_double(35.2137);
        });
    vm.register_native("Landroid/location/Location;", "getAccuracy", "()F",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("acc") : Value::from_float(15.0f);
        });
    vm.register_native("Landroid/location/Location;", "getProvider", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("provider") : Value::from_obj(v.new_string("fused"));
        });
    vm.register_native("Landroid/location/LocationManager;", "getLastKnownLocation", "(Ljava/lang/String;)Landroid/location/Location;",
        [](DalvikVM& v, const std::vector<Value>&) {
            if (!HardwareBridge::settings().location_enabled) return Value::null_val();
            return Value::from_obj(make_android_location(v, HardwareBridge::get_current_location()));
        });

    vm.ensure_class("Lcom/google/android/gms/location/FusedLocationProviderClient;");
    vm.register_native("Lcom/google/android/gms/location/LocationServices;", "getFusedLocationProviderClient", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/android/gms/location/FusedLocationProviderClient;"));
        });
    vm.register_native("Lcom/google/android/gms/location/FusedLocationProviderClient;", "getLastLocation",
        "()Lcom/google/android/gms/tasks/Task;",
        [](DalvikVM& v, const std::vector<Value>&) {
            if (!HardwareBridge::settings().gms_enabled || !HardwareBridge::settings().location_enabled) {
                return Value::from_obj(make_completed_task(v, Value::null_val()));
            }
            auto loc = make_android_location(v, HardwareBridge::get_current_location());
            return Value::from_obj(make_completed_task(v, Value::from_obj(loc)));
        });

    // ========================================================================
    // 4. Google Sign-In & Android AccountManager (microG Account Bridge)
    // ========================================================================
    vm.ensure_class("Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;");
    vm.register_native("Lcom/google/android/gms/auth/api/signin/GoogleSignIn;", "getLastSignedInAccount",
        "(Landroid/content/Context;)Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto info = HardwareBridge::get_google_account();
            if (!info.signed_in) return Value::null_val();
            auto acc = v.new_object("Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;");
            acc->set_field("email", Value::from_obj(v.new_string(info.email)));
            acc->set_field("displayName", Value::from_obj(v.new_string(info.display_name.empty() ? info.email : info.display_name)));
            acc->set_field("id", Value::from_obj(v.new_string(info.account_id.empty() ? "microg-local-user" : info.account_id)));
            return Value::from_obj(acc);
        });
    vm.register_native("Lcom/google/android/gms/auth/api/signin/GoogleSignIn;", "getClient", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/android/gms/auth/api/signin/GoogleSignInClient;"));
        });
    vm.register_native("Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;", "getEmail", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) { return (!a.empty() && a[0].obj) ? a[0].obj->get_field("email") : Value::null_val(); });
    vm.register_native("Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;", "getDisplayName", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) { return (!a.empty() && a[0].obj) ? a[0].obj->get_field("displayName") : Value::null_val(); });
    vm.register_native("Lcom/google/android/gms/auth/api/signin/GoogleSignInAccount;", "getId", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) { return (!a.empty() && a[0].obj) ? a[0].obj->get_field("id") : Value::null_val(); });

    vm.register_native("Landroid/accounts/AccountManager;", "get", "(Landroid/content/Context;)Landroid/accounts/AccountManager;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/accounts/AccountManager;")); });
    vm.register_native("Landroid/accounts/AccountManager;", "getAccountsByType", "(Ljava/lang/String;)[Landroid/accounts/Account;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto info = HardwareBridge::get_google_account();
            if (!info.signed_in) return Value::from_obj(v.new_array("[Landroid/accounts/Account;", 0));
            auto arr = v.new_array("[Landroid/accounts/Account;", 1);
            auto ac = v.new_object("Landroid/accounts/Account;");
            ac->set_field("name", Value::from_obj(v.new_string(info.email)));
            ac->set_field("type", Value::from_obj(v.new_string("com.google")));
            arr->array_elems[0] = Value::from_obj(ac);
            return Value::from_obj(arr);
        });

    // ========================================================================
    // 5. Firebase App, Analytics & Cloud Messaging (FCM)
    // ========================================================================
    vm.ensure_class("Lcom/google/firebase/FirebaseApp;");
    vm.register_native("Lcom/google/firebase/FirebaseApp;", "initializeApp", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/firebase/FirebaseApp;"));
        });
    vm.register_native("Lcom/google/firebase/FirebaseApp;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/firebase/FirebaseApp;"));
        });

    vm.ensure_class("Lcom/google/firebase/analytics/FirebaseAnalytics;");
    vm.register_native("Lcom/google/firebase/analytics/FirebaseAnalytics;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/firebase/analytics/FirebaseAnalytics;"));
        });
    vm.register_native("Lcom/google/firebase/analytics/FirebaseAnalytics;", "logEvent", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    vm.ensure_class("Lcom/google/firebase/messaging/FirebaseMessaging;");
    vm.register_native("Lcom/google/firebase/messaging/FirebaseMessaging;", "getInstance",
        "()Lcom/google/firebase/messaging/FirebaseMessaging;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/firebase/messaging/FirebaseMessaging;"));
        });
    vm.register_native("Lcom/google/firebase/messaging/FirebaseMessaging;", "getToken",
        "()Lcom/google/android/gms/tasks/Task;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(make_completed_task(v, Value::from_obj(v.new_string("shvungup-microg-fcm-token-v1"))));
        });
    vm.register_native("Lcom/google/firebase/messaging/FirebaseMessaging;", "subscribeToTopic",
        "(Ljava/lang/String;)Lcom/google/android/gms/tasks/Task;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(make_completed_task(v, Value::null_val())); });
    vm.register_native("Lcom/google/firebase/messaging/FirebaseMessaging;", "unsubscribeFromTopic",
        "(Ljava/lang/String;)Lcom/google/android/gms/tasks/Task;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(make_completed_task(v, Value::null_val())); });

    // ========================================================================
    // 6. Google Maps SDK Compatibility (MapView, GoogleMap, LatLng)
    // ========================================================================
    vm.ensure_class("Lcom/google/android/gms/maps/MapView;", "Landroid/widget/FrameLayout;");
    vm.ensure_class("Lcom/google/android/gms/maps/GoogleMap;");
    vm.register_native("Lcom/google/android/gms/maps/MapsInitializer;", "initialize", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0); });
    vm.register_native("Lcom/google/android/gms/maps/MapView;", "getMapAsync",
        "(Lcom/google/android/gms/maps/OnMapReadyCallback;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) {
                auto gmap = v.new_object("Lcom/google/android/gms/maps/GoogleMap;");
                v.invoke_method(a[1].obj->class_desc, "onMapReady",
                                "(Lcom/google/android/gms/maps/GoogleMap;)V", {a[1], Value::from_obj(gmap)}, true);
            }
            return Value::null_val();
        });
    vm.register_native("Lcom/google/android/gms/maps/GoogleMap;", "getUiSettings",
        "()Lcom/google/android/gms/maps/UiSettings;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Lcom/google/android/gms/maps/UiSettings;")); });
    vm.register_native("Lcom/google/android/gms/maps/model/LatLng;", "<init>", "(DD)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                a[0].obj->set_field("latitude", a[1]);
                a[0].obj->set_field("longitude", a[2]);
            }
            return Value::null_val();
        });

    // ========================================================================
    // 7. Privacy-Preserving Advertising ID (microG zeroed ID)
    // ========================================================================
    vm.register_native("Lcom/google/android/gms/ads/identifier/AdvertisingIdClient;", "getAdvertisingIdInfo",
        "(Landroid/content/Context;)Lcom/google/android/gms/ads/identifier/AdvertisingIdClient$Info;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto info = v.new_object("Lcom/google/android/gms/ads/identifier/AdvertisingIdClient$Info;");
            info->set_field("id", Value::from_obj(v.new_string("00000000-0000-0000-0000-000000000000")));
            info->set_field("lat", Value::from_bool(true));
            return Value::from_obj(info);
        });
    vm.register_native("Lcom/google/android/gms/ads/identifier/AdvertisingIdClient$Info;", "getId", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) { return (!a.empty() && a[0].obj) ? a[0].obj->get_field("id") : Value::null_val(); });
    vm.register_native("Lcom/google/android/gms/ads/identifier/AdvertisingIdClient$Info;", "isLimitAdTrackingEnabled", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
}

} // namespace og
