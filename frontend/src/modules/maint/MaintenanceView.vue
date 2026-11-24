<script setup lang="ts">
import { ref } from 'vue';
import WorkOrdersPanel from './WorkOrdersPanel.vue';
import SopPanel from './SopPanel.vue';
import PdfPanel from './PdfPanel.vue';
import RoiPanel from './RoiPanel.vue';
import WindowsPanel from './WindowsPanel.vue';
import CalibrationPanel from './CalibrationPanel.vue';

/**
 * 维护模块（阶段 D 第五期）。
 * 旧页面 maint 五个页签（SOP / PDF Import / ROI Calculator / 批量导入 /
 * Maintenance Windows）一一对应；旧第 15 页 calib（标定）按归属结论并入本模块
 * 作第六个页签（后端无 page.calib，calibration.write 归 maintenance 域，
 * 详见 CalibrationPanel 头注）。旧页面后端不可达时工单/窗口表直接报错，
 * Vue 版一致，不造演示数据。
 */

const tab = ref<'orders' | 'sop' | 'pdf' | 'roi' | 'mwin' | 'calib'>('orders');
</script>

<template>
  <section class="page">
    <h2>维护管理</h2>
    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'orders' }" @click="tab = 'orders'">工单</button>
      <button class="tab-btn" :class="{ active: tab === 'sop' }" @click="tab = 'sop'">SOP</button>
      <button class="tab-btn" :class="{ active: tab === 'pdf' }" @click="tab = 'pdf'">PDF 导入</button>
      <button class="tab-btn" :class="{ active: tab === 'roi' }" @click="tab = 'roi'">ROI 计算</button>
      <button class="tab-btn" :class="{ active: tab === 'mwin' }" @click="tab = 'mwin'">维护窗口</button>
      <button class="tab-btn" :class="{ active: tab === 'calib' }" @click="tab = 'calib'">标定</button>
    </div>
    <WorkOrdersPanel v-if="tab === 'orders'" />
    <SopPanel v-else-if="tab === 'sop'" />
    <PdfPanel v-else-if="tab === 'pdf'" />
    <RoiPanel v-else-if="tab === 'roi'" />
    <WindowsPanel v-else-if="tab === 'mwin'" />
    <CalibrationPanel v-else />
  </section>
</template>
