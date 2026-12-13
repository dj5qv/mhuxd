<script>
  import { onMount, onDestroy } from 'svelte';
  import ConnectionOverlay from './lib/ConnectionOverlay.svelte';
  import TopBar from './lib/TopBar.svelte';
  import TabNav from './lib/TabNav.svelte';
  import SideMenu from './lib/SideMenu.svelte';
  import HomeSummary from './lib/HomeSummary.svelte';
  import DaemonPorts from './lib/DaemonPorts.svelte';
  import DaemonSettings from './lib/DaemonSettings.svelte';
  import KeyerPage from './lib/KeyerPage.svelte';
  import { connectWs, disconnectWs, onWsEvent } from './lib/ws.js';
  import { loadAllData, apiGet } from './lib/api.js';

  let runtime = null;
  let daemonCfg = null;
  let devices = [];
  let configDevices = [];
  let connectors = [];
  let metadata = null;
  let keyers = [];
  let loading = true;
  let error = '';



  const parseHash = () => {
    const h = location.hash.replace(/^#\/?/, '');
    const [t, m] = h.split('/');
    return { tab: t || 'daemon', menu: m || '' };
  };
  const initHash = parseHash();
  let activeTab = initHash.tab;
  let activeMenu = initHash.menu || 'summary';

  const baseTabs = [
    { id: 'daemon', label: 'Daemon' }
  ];

  const daemonMenus = [
    { id: 'summary', label: 'Summary', title: 'Summary' },
    { id: 'ports', label: 'Ports', title: 'Daemon Ports Configuration and Routing' },
    { id: 'settings', label: 'Settings', title: 'Daemon Settings' },
    { id: 'action', label: 'Action', title: 'Daemon Actions', disabled: true }
  ];



  const keyerMenus = [
    { id: 'mode', label: 'Keyer Mode', title: 'Keyer Mode', depends: 'has.keyer_mode' },
    { id: 'radio', label: 'Radio', title: 'Radio Communication Parameters', depends: 'has.r1' },
    { id: 'aux', label: 'AUX', title: 'AUX Communication Parameters', depends: 'has.aux' },
    { id: 'fsk', label: 'FSK', title: 'FSK Channel Parameters', depends: 'has.fsk1' },
    { id: 'ptt', label: 'PTT', title: 'PTT Configuration', depends: 'has.ptt_settings' },
    { id: 'audio', label: 'Audio', title: 'Audio Configuration', depends: 'has.audio_switching' },
    { id: 'display', label: 'Display', title: 'Display Configuration', depends: 'has.display' },
    { id: 'cw', label: 'CW', title: 'CW Settings', depends: 'has.winkey' },
    { id: 'cw_messages', label: 'CW/FSK Messages', title: 'Messages', depends: 'has.winkey' },
    { id: 'sm_antsw_load_store', label: 'Switching / Load, Store', title: 'Antenna Switching / Load & Store', depends: 'has.sm_commands' },
    { id: 'sm_antsw_settings', label: 'Switching / Settings', title: 'Antenna Switching / Settings', depends: 'has.sm_commands' },
    { id: 'sm_antsw_outputs', label: 'Switching / Outputs', title: 'Antenna Switching / Outputs', depends: 'has.sm_commands' },
    { id: 'sm_antsw_ant_list', label: 'Switching / Antennas', title: 'Antenna Switching / Antennas', depends: 'has.sm_commands' },
    { id: 'sm_antsw_vr_list', label: 'Switching / Virt. Rotators', title: 'Antenna Switching / Virtual Rotators', depends: 'has.sm_commands' },
    { id: 'sm_antsw_grp_list', label: 'Switching / Ant. Groups', title: 'Antenna Switching / Antenna Groups', depends: 'has.sm_commands' },
    { id: 'sm_antsw_band_list', label: 'Switching / Bands', title: 'Antenna Switching / Bands', depends: 'has.sm_commands' },
    { id: 'all_params', label: 'All Parameters', title: 'All Keyer Parameters' }
  ];

  const dependsMap = {
    'has.keyer_mode': 'HAS_KEYER_MODE',
    'has.r1': 'HAS_R1',
    'has.aux': 'HAS_AUX',
    'has.fsk1': 'HAS_FSK1',
    'has.ptt_settings': 'HAS_PTT_SETTINGS',
    'has.audio_switching': 'HAS_AUDIO_SWITCHING',
    'has.display': 'HAS_DISPLAY',
    'has.winkey': 'HAS_WINKEY',
    'has.sm_commands': 'HAS_SM_COMMANDS'
  };



  const updateHash = () => {
    const h = `#${activeTab}/${activeMenu}`;
    if (location.hash !== h) history.replaceState(null, '', h);
  };

  const setTab = (id) => {
    activeTab = id;
    if (id === 'daemon') activeMenu = 'summary';
    else if (id.startsWith('keyer:')) activeMenu = '';
    else activeMenu = 'summary';
  };

  const refreshDeviceConfig = async (serial) => {
    try {
      const updated = await apiGet(`/api/v1/config/devices/${serial}`);
      configDevices = configDevices.map((d) => (d.serial === serial ? updated : d));
    } catch {
      // silently ignore — we're already in an error handler
    }
  };

  const fwString = (d) => {
    if (!d) return '';
    const major = d.verFwMajor ?? 0;
    const minor = d.verFwMinor ?? 0;
    const beta = d.verFwBeta ? 'b' : '';
    return `${major}.${minor}${beta}`;
  };

  // A reload fetches several endpoints. A WebSocket event can arrive while it
  // runs, and the reply may have been made before that change happened: a
  // keyer coming online triggers a reload and also starts rigctld, whose
  // connector_client event would then be overwritten by the older port list.
  // So changes from events during a reload are kept and applied again on top
  // of the reloaded data. Only the most recent reload's result is used.
  let reloadSeq = 0;
  let pendingPatches = null;     // array while a reload is running

  const applyPatch = (patch) => {
    patch();
    if (pendingPatches) pendingPatches.push(patch);
  };

  const reloadData = async () => {
    const seq = ++reloadSeq;
    if (!pendingPatches) pendingPatches = [];
    try {
      const data = await loadAllData();
      if (seq !== reloadSeq) return;   // a newer reload is running
      runtime = data.runtime;
      daemonCfg = data.daemonCfg;
      devices = data.devices;
      configDevices = data.configDevices;
      connectors = data.connectors;
      metadata = data.metadata;
      for (const patch of pendingPatches) patch();
      pendingPatches = null;
    } catch (err) {
      if (seq === reloadSeq) pendingPatches = null;
      console.error('Failed to reload data:', err);
      throw err;
    }
  };

  // Subscribe to WS events
  const unsubStatus = onWsEvent('status', (data) => {
    const known = devices.find(d => d.serial === data.serial);

    // A keyer the UI doesn't know about yet just reported its state — pull the
    // complete device and config info (same as a manual reload) to create its tab.
    if (!known) {
      reloadData().catch(() => { /* keep current state on failure */ });
      return;
    }

    // Known keyer came ONLINE: the firmware version we show is either missing or
    // remembered from a previous run. Reload to pick up what the handshake reported.
    if (data.status === 'ONLINE' && known.status !== 'ONLINE') {
      reloadData().catch(() => { /* keep current state on failure */ });
      return;
    }

    applyPatch(() => {
      devices = devices.map(d =>
        d.serial === data.serial ? { ...d, status: data.status } : d
      );
    });
  });
  // A keyer got removed, possibly by another client.
  const unsubRemoved = onWsEvent('device_removed', (data) => {
    applyPatch(() => {
      devices = devices.filter((d) => d.serial !== data.serial);
      configDevices = configDevices.filter((d) => d.serial !== data.serial);
      connectors = connectors.filter((c) => c.serial !== data.serial);
    });
  });
  // A keyer got a new name, possibly from another client.
  const unsubRenamed = onWsEvent('device_renamed', (data) => {
    applyPatch(() => {
      devices = devices.map((d) =>
        d.serial === data.serial ? { ...d, name: data.name } : d
      );
    });
  });
  // A port stopped working. It keeps its settings, only the status changes.
  const unsubConStatus = onWsEvent('connector_status', (data) => {
    applyPatch(() => {
      connectors = connectors.map((c) =>
        c.id === data.id ? { ...c, status: data.status } : c
      );
    });
  });
  // An application opened a port (client) or left it (client null).
  const unsubConClient = onWsEvent('connector_client', (data) => {
    applyPatch(() => {
      connectors = connectors.map((c) =>
        c.id === data.id ? { ...c, client: data.client } : c
      );
    });
  });
  const unsubUsb = onWsEvent('usb_connection', (data) => {
    console.log('USB Event:', data);
  });

  onMount(async () => {
    try {
      await reloadData();
      connectWs(async () => {
        try { await reloadData(); } catch { /* pick up state from WS events */ }
      });
    } catch (err) {
      error = err?.message || 'Failed to load data';
      // connectWs will keep retrying automatically
      connectWs(async () => {
        try { await reloadData(); } catch { }
      });
    } finally {
      loading = false;
    }

    const onHashChange = () => {
      const h = parseHash();
      if (h.tab !== activeTab) activeTab = h.tab;
      if (h.menu && h.menu !== activeMenu) activeMenu = h.menu;
    };
    window.addEventListener('hashchange', onHashChange);
    return () => {
      window.removeEventListener('hashchange', onHashChange);
    };
  });

  onDestroy(() => {
    disconnectWs();
    unsubStatus();
    unsubRemoved();
    unsubRenamed();
    unsubConStatus();
    unsubConClient();
    unsubUsb();
  });

  const buildKeyers = (cfgDevices, devs) => {
    const bySerial = new Map((devs || []).map((d) => [d.serial, d]));
    if (cfgDevices && cfgDevices.length) {
      return cfgDevices.map((cfg) => {
        const dev = bySerial.get(cfg.serial) || {};
        return {
          serial: cfg.serial,
          type: cfg.type,
          name: dev.name || cfg.serial,
          model: dev.model || '',
          status: dev.status || '',
          radios: dev.radios || []
        };
      });
    }
    return (devs || []).map((dev) => ({
      serial: dev.serial,
      type: null,
      name: dev.name || dev.serial,
      model: dev.model || '',
      status: dev.status || '',
      radios: dev.radios || []
    }));
  };

  $: keyers = buildKeyers(configDevices, devices);
  $: tabs = [...baseTabs, ...keyers.map((k) => ({ id: `keyer:${k.serial}`, label: k.name, serial: k.serial, status: k.status }))];

  const keyerFlagsForSerial = (serial) => {
    const cfg = keyers.find((k) => k.serial === serial);
    if (!cfg || cfg.type == null || !metadata?.devicetypes) return [];
    const devType = metadata.devicetypes.find((d) => d.type === cfg.type);
    return devType?.flags || [];
  };


  const visibleKeyerMenus = (serial) => {
    const flags = keyerFlagsForSerial(serial);
    return keyerMenus.filter((m) => {
      if (!m.depends) return true;
      const flag = dependsMap[m.depends];
      return flag ? flags.includes(flag) : false;
    });
  };

  $: activeSerial = activeTab.startsWith('keyer:') ? activeTab.split(':')[1] : '';
  $: activeKeyer = activeSerial ? keyers.find((k) => k.serial === activeSerial) : null;
  $: activeKeyerFlags = activeSerial && keyers && metadata ? keyerFlagsForSerial(activeSerial) : [];
  $: activeKeyerMenus = activeSerial && keyers && metadata ? visibleKeyerMenus(activeSerial) : [];

  // Leave the tab of a keyer that is gone.
  $: if (!loading && activeSerial && !activeKeyer) setTab('daemon');

  // Keyers differ in their menus. Open the first one unless the menu is there,
  // as after selecting the tab or when the URL names a menu this keyer lacks.
  $: if (activeKeyer && metadata && !activeKeyerMenus.some((m) => m.id === activeMenu)) {
    activeMenu = activeKeyerMenus[0]?.id || 'summary';
  }

  $: activeMenuId = (activeMenu || '').toLowerCase();

  $: activeTab, activeMenu, updateHash();

  $: activeMenuMeta =
    activeTab === 'daemon'
      ? daemonMenus.find((m) => m.id === activeMenuId) || null
      : activeTab.startsWith('keyer:')
        ? activeKeyerMenus.find((m) => m.id === activeMenuId) || null
        : null;

  $: activeTabLabel =
    activeTab === 'daemon'
      ? 'Daemon'
      : activeTab.startsWith('keyer:')
        ? (activeKeyer?.name || activeSerial || 'Keyer')
        : '';

  $: activePageTitle = activeMenuMeta?.title || (activeTab.startsWith('keyer:') ? 'Keyer' : '');
  $: breadcrumb = activeTabLabel
    ? (activeMenuMeta?.label ? `${activeTabLabel} >> ${activeMenuMeta.label}` : activeTabLabel)
    : '';

  $: sideMenuItems =
    activeTab === 'daemon' ? daemonMenus
    : activeTab.startsWith('keyer:') ? activeKeyerMenus
    : [];

</script>

<div class="page">
  <ConnectionOverlay />

  <TopBar hostname={runtime?.hostname || '—'} version={runtime?.daemon?.version || '—'} />

  <TabNav {tabs} {activeTab} on:select={(e) => setTab(e.detail)} />

  <div class="layout">
    <SideMenu items={sideMenuItems} activeId={activeMenuId} on:select={(e) => activeMenu = e.detail} />

    <main class="main">
      <div class="breadcrumbs">{breadcrumb}</div>

      <h1>{activePageTitle}</h1>

      {#if loading}
        <div class="loading">Loading…</div>
      {:else if error}
        <div class="error">{error}</div>
      {:else}
        {#if activeTab === 'daemon' && activeMenu === 'summary'}
          <HomeSummary {runtime} {daemonCfg} {devices} {connectors} {fwString} {reloadData} />
        {:else if activeTab === 'daemon' && activeMenu === 'ports'}
          <DaemonPorts {connectors} {keyers} {devices} {metadata} {reloadData} />
        {:else if activeTab === 'daemon' && activeMenu === 'settings'}
          <DaemonSettings bind:daemonCfg />
        {:else if activeTab.startsWith('keyer:')}
          <KeyerPage
            {activeSerial}
            {activeMenuId}
            {activeKeyer}
            {activeKeyerFlags}
            bind:configDevices
            {metadata}
            {keyers}
            {refreshDeviceConfig}
          />
        {:else}
          <section class="section">
            <div class="section-title">Keyer</div>
            <div class="panel">
              <div class="placeholder">Keyer pages will be implemented next.</div>
            </div>
          </section>
        {/if}
      {/if}
    </main>
  </div>
</div>
