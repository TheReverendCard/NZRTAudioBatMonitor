#include "nzrt/RTClipLease.h"
#include <cassert>
int main() {
    RTClipLease lease;
    lease.publish(true,true); lease.publishShadow(true);
    assert(lease.claim()); assert(lease.claimShadow());
    lease.delivery=false;
    lease.score.store(RTClipLease::Reported);
    assert(!lease.releasable());
    lease.shadow.store(RTClipLease::Done);
    assert(!lease.releasable());
    lease.shadow.store(RTClipLease::Reported);
    assert(lease.releasable());
    lease.publish(false,true); lease.publishShadow(false);
    assert(!lease.claimShadow());
    lease.delivery=false;
    lease.score.store(RTClipLease::Reported);
    lease.shadow.store(RTClipLease::Reported);
    assert(lease.releasable());
}
