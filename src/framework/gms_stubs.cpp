#include "opengesher/framework.h"

namespace og {

void register_gms_stubs_on_vm(DalvikVM& vm) {
    // Google Play Services / microG compatibility layer
    // Prevents crashes on apps checking GoogleApiAvailability, Firebase, or Tasks
    vm.ensure_class("Lcom/google/android/gms/common/GoogleApiAvailability;");
    vm.register_native("Lcom/google/android/gms/common/GoogleApiAvailability;", "getInstance",
        "()Lcom/google/android/gms/common/GoogleApiAvailability;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Lcom/google/android/gms/common/GoogleApiAvailability;"));
        });
    vm.register_native("Lcom/google/android/gms/common/GoogleApiAvailability;", "isGooglePlayServicesAvailable", "",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_int(0); // ConnectionResult.SUCCESS (microG compatible)
        });

    // FirebaseApp / FirebaseAnalytics safe stubs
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

    // GMS Tasks
    vm.ensure_class("Lcom/google/android/gms/tasks/Task;");
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "isSuccessful", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnCompleteListener", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnSuccessListener", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Lcom/google/android/gms/tasks/Task;", "addOnFailureListener", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
}

} // namespace og
