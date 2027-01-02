#pragma once
#include <cstring>
#include <vector>
using nvs_handle_t=int;
using esp_err_t=int;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READONLY, NVS_READWRITE, FAILURE };
std::vector<unsigned char> nv, transient;
bool damagedWrite=false, failedCommit=false;
unsigned commits=0;
int nvs_open(const char*,int mode,nvs_handle_t* handle) {
  *handle=1;
  return mode==NVS_READONLY && nv.empty()?ESP_ERR_NVS_NOT_FOUND:ESP_OK;
}
int nvs_get_blob(nvs_handle_t,const char*,void* out,size_t* length) {
  if(nv.empty() || nv.size()>*length) return FAILURE;
  memcpy(out,nv.data(),nv.size()); *length=nv.size(); return ESP_OK;
}
int nvs_set_blob(nvs_handle_t,const char*,const void* data,size_t length) {
  auto p=static_cast<const unsigned char*>(data);
  transient.assign(p,p+length);
  if(damagedWrite) transient[4]^=1;
  return ESP_OK;
}
int nvs_commit(nvs_handle_t) {
  if (failedCommit) return FAILURE;
  nv=transient; ++commits; return ESP_OK;
}
void nvs_close(nvs_handle_t) { transient.clear(); }
