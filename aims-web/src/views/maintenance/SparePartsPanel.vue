<template>
  <div>
    <div class="toolbar">
      <el-input v-model="kw" :placeholder="t('mt.partSearch')" clearable style="width: 220px" />
      <el-switch v-model="lowOnly" :active-text="t('mt.lowStock', [LOW])" />
      <div class="grow" />
      <el-button v-can="['admin', 'maintainer']" type="primary" @click="openForm()">{{ t('mt.newPart') }}</el-button>
    </div>
    <el-table v-cards v-loading="loading" :data="shown" border stripe>
      <el-table-column prop="part_code" :label="t('mt.partCode')" width="140" sortable />
      <el-table-column prop="name" :label="t('dev.name')" min-width="160" />
      <el-table-column prop="supplier" :label="t('mt.supplier')" width="140" />
      <el-table-column :label="t('mt.price')" width="100" align="right"><template #default="{ row }">{{ fmtNum(row.unit_price) }}</template></el-table-column>
      <el-table-column :label="t('mt.stock')" width="100" align="right" sortable :sort-by="'stock_qty'">
        <template #default="{ row }"><b :class="{ low: row.stock_qty <= LOW }">{{ row.stock_qty }}</b></template>
      </el-table-column>
      <el-table-column :label="t('common.actions')" width="200">
        <template #default="{ row }">
          <el-button v-can="['admin', 'maintainer']" link type="success" @click="adjust(row, 1)">{{ t('mt.in') }}</el-button>
          <el-button v-can="['admin', 'maintainer']" link type="warning" :disabled="row.stock_qty <= 0" @click="adjust(row, -1)">{{ t('mt.out') }}</el-button>
          <el-button v-can="['admin', 'maintainer']" link @click="openForm(row)">{{ t('common.edit') }}</el-button>
        </template>
      </el-table-column>
    </el-table>

    <el-dialog v-model="open" :title="editing ? t('common.edit') : t('mt.newPart')" width="460px">
      <el-form label-width="80px">
        <el-form-item :label="t('mt.partCode')" required><el-input v-model.trim="form.part_code" :disabled="!!editing" /></el-form-item>
        <el-form-item :label="t('dev.name')" required><el-input v-model.trim="form.name" /></el-form-item>
        <el-form-item :label="t('mt.supplier')"><el-input v-model.trim="form.supplier" /></el-form-item>
        <el-form-item :label="t('mt.price')"><el-input-number v-model="form.unit_price" :min="0" :controls="false" style="width: 100%" /></el-form-item>
        <el-form-item v-if="!editing" :label="t('mt.stock')"><el-input-number v-model="form.stock_qty" :min="0" style="width: 100%" /></el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
        <el-button type="primary" :disabled="!form.part_code || !form.name" @click="save">{{ t('common.save') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { maintApi } from '@/api/maintenance'
import type { SparePart } from '@/api/types3'
import { fmtNum } from '@/utils/format'

const LOW = 2
const { t } = useI18n()
const rows = ref<SparePart[]>([]), loading = ref(false)
const kw = ref(''), lowOnly = ref(false)
const shown = computed(() => rows.value.filter(r => (!lowOnly.value || r.stock_qty <= LOW) && (!kw.value || (r.part_code + r.name).toLowerCase().includes(kw.value.toLowerCase()))))
async function load() { loading.value = true; try { rows.value = await maintApi.parts() } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false } }
onMounted(load)
async function adjust(p: SparePart, sign: 1 | -1) {
  const { value } = await ElMessageBox.prompt(t(sign > 0 ? 'mt.inPrompt' : 'mt.outPrompt', [p.name]), t(sign > 0 ? 'mt.in' : 'mt.out'), {
    inputPattern: /^[1-9]\d*$/, inputErrorMessage: t('mt.qtyErr'), inputValue: '1',
  })
  const n = Number(value) * sign
  if (p.stock_qty + n < 0) return ElMessage.error(t('mt.notEnough'))
  try { await maintApi.adjustStock(p.id, n); load() } catch (e: any) { ElMessage.error(e.message) }
}
const open = ref(false), editing = ref<SparePart | null>(null)
const form = reactive({ part_code: '', name: '', supplier: '', unit_price: null as number | null, stock_qty: 0, device_model_id: null as number | null })
function openForm(p?: SparePart) {
  editing.value = p ?? null
  Object.assign(form, { part_code: '', name: '', supplier: '', unit_price: null, stock_qty: 0, device_model_id: null }, p ? { ...p, supplier: p.supplier ?? '' } : {})
  open.value = true
}
async function save() {
  try {
    if (editing.value) await maintApi.updatePart(editing.value.id, { name: form.name, supplier: form.supplier || null, unit_price: form.unit_price })
    else await maintApi.createPart({ ...form, supplier: form.supplier || null })
    ElMessage.success(t('common.saved')); open.value = false; load()
  } catch (e: any) { ElMessage.error(e.message) }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.low { color: var(--el-color-danger); }
</style>
