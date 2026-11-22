/** TrendChart 的数据结构（放在独立文件：<script setup> 里的 export 不能被其他文件导入） */
export interface Series {
  label: string
  points: { x: string | number | Date; y: number | null }[]
  color?: string
  dashed?: boolean
}
