// ===== Initialize =====
document.addEventListener('DOMContentLoaded', function() {
  loadDemoData();
  renderGateways();
  loadGatewaysFromDatabase();
  renderAssets();
  initHealthChart();
  setupDAPage();
  aiBindDeviceSelects();
  aiRenderQuick();
});
