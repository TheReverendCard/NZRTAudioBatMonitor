#pragma once
// Keep your edited copy outside the checkout. Use string literals for all
// credentials. Existing devices load their saved MeshCore preferences.
#define V2_ADMIN_PASSWORD ""
#define V2_RECEIVER_URL ""
#define V2_RECEIVER_TOKEN ""

// Define both numeric coordinates for local sunrise/sunset in New Zealand.
// Latitude is signed. Longitude is east-positive. Neither is printed by the
// public day-status command. The private build will contain these values.
// #define V2_SITE_LATITUDE ...
// #define V2_SITE_LONGITUDE ...
#if !defined(V2_SITE_LATITUDE) || !defined(V2_SITE_LONGITUDE)
#error "Configure both local solar schedule coordinates outside the repository"
#endif
