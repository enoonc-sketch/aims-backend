<template>
  <el-table v-cards :data="rows" size="small" border class="mb">
    <el-table-column :label="t('dev.name')" min-width="200">
      <template #default="{ row }">{{ row.name ?? row.id }} <el-tag v-if="row.recommended" type="success" size="small" effect="dark">{{ t('ai.recommended') }}</el-tag></template>
    </el-table-column>
    <el-table-column :label="t('ai.params')" width="110"><template #default="{ row }">{{ row.params ?? '—' }} {{ row.quant ?? '' }}</template></el-table-column>
    <el-table-column :label="t('ai.size')" width="90"><template #default="{ row }">{{ fmtBytes(row.size_bytes) }}</template></el-table-column>
    <el-table-column :label="t('ai.ram')" width="130">
      <template #default="{ row }">{{ row.required_ram_gb.toFixed(1) }} GB <el-tag size="small" :type="fitType(row.ram_fit)">{{ t('ai.fit.' + row.ram_fit, row.ram_fit) }}</el-tag></template>
    </el-table-column>
    <el-table-column :label="t('ai.speed')" width="80"><template #default="{ row }">{{ t('ai.spd.' + row.speed_label, row.speed_label) }}</template></el-table-column>
    <el-table-column :label="t('common.actions')" width="140">
      <template #default="{ row }">
        <el-tag v-if="row.active" type="success" size="small">{{ t('ai.active') }}</el-tag>
        <el-button v-else-if="row.in_db" link type="success" :loading="busy === row.id" @click="$emit('activate', kind, row.id)">{{ t('ai.activate') }}</el-button>
        <el-button v-else link type="primary" :disabled="!row.qualifies" :loading="busy === row.id" @click="$emit('download', row.id)">{{ t('ai.download') }}</el-button>
      </template>
    </el-table-column>
  </el-table>
</template>

<script setup lang="ts">
import { useI18n } from 'vue-i18n'
import type { ModelReco } from '@/api/types2'
import { fmtBytes } from '@/utils/format'
defineProps<{ rows: ModelReco[]; kind: 'llm' | 'embedding'; busy: string | null }>()
defineEmits<{ download: [string]; activate: ['llm' | 'embedding', string] }>()
const { t } = useI18n()
const fitType = (f: string) => (f === 'comfortable' ? 'success' : f === 'tight' ? 'warning' : f === 'insufficient' ? 'danger' : 'info')
</script>

<style scoped>.mb { margin-bottom: 12px; }</style>
