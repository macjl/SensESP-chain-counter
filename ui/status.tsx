// SPDX-License-Identifier: Apache-2.0
// Built as the entry point of the espOS UI by build.sh.
import { mount, registerPage } from "./mount";
import { StatusPage } from "./pages/status";

function ChainCounterStatus() {
  return (
    <>
      <p class="row"><a href="/windlass">Windlass control →</a></p>
      <StatusPage />
    </>
  );
}

registerPage({ path: "/", title: "Status", page: ChainCounterStatus, order: 10 });
mount();
