// SPDX-License-Identifier: GPL-3.0-or-later
import { common } from '@kit.AbilityKit';
import { KeyCode } from '@kit.InputKit';
import mac, { DownloadEntry, DownloadResult, DownloadTask } from 'libhonguo.so';
import { DownloadPicker, canExtractApps, downloadError, extractError, fileSize } from '../host/DownloadPicker';

enum View { Files, Item, Create, Rename, Delete }

const INK: string = '#142F2B';
const PINE: string = '#105D50';
const DIM: string = '#526961';
const SOFT: string = '#E7F2EC';

@Component
export struct MacDownloads {
  @Prop @Watch('back') backAction: number = 0;
  onClose: () => void = () => {};
  @State private view: View = View.Files;
  @State private folder: string = '';
  @State private entries: DownloadEntry[] = [];
  @State private selected: DownloadEntry | undefined = undefined;
  @State private draft: string = '';
  @State private busy: string = '';
  @State private note: string = '';
  @State private error: string = '';
  private context: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
  private picker: DownloadPicker = new DownloadPicker(this.context);
  private alive: boolean = true;
  private scroller: Scroller = new Scroller();

  aboutToAppear(): void {
    this.reload('');
  }

  aboutToDisappear(): void {
    this.alive = false;
  }

  private back(): void {
    if (this.busy.length) return;
    this.note = '';
    this.error = '';
    if (this.view === View.Rename || this.view === View.Delete) {
      this.view = View.Item;
    } else if (this.view !== View.Files) {
      this.view = View.Files;
      this.selected = undefined;
    } else if (this.folder.length) {
      this.reload(this.folder.substring(0, Math.max(0, this.folder.lastIndexOf('/'))));
    } else {
      this.onClose();
    }
  }

  private async reload(folder: string, message: string = ''): Promise<void> {
    if (!this.alive) return;
    this.busy = '正在读取文件…';
    this.error = '';
    this.note = '';
    this.view = View.Files;
    this.selected = undefined;
    try {
      const result = await mac.downloads(this.context.filesDir, { action: 'list', folder: folder });
      if (!this.alive) return;
      if (result.status !== 0) {
        this.error = downloadError(result.status);
        if (folder === this.folder) this.entries = [];
        return;
      }
      const moved = this.folder !== folder;
      this.folder = folder;
      this.entries = result.entries;
      this.note = message || (result.skipped ? '有 ' + result.skipped + ' 个项目无法读取。' : '');
      if (moved) this.scroller.scrollTo({ xOffset: 0, yOffset: 0 });
    } catch {
      if (this.alive) this.error = '无法读取下载文件夹，请重试。';
    } finally {
      if (this.alive) this.busy = '';
    }
  }

  private async importFiles(): Promise<void> {
    if (this.busy.length) return;
    this.busy = '正在选择文件…';
    this.error = '';
    this.note = '';
    try {
      const files = await this.picker.select();
      if (!this.alive || !files.length) return;
      let copied: number = 0;
      let last: string = '';
      let reason: string = '';
      for (let i = 0; i < files.length && this.alive; ++i) {
        this.busy = '正在导入 ' + (i + 1) + ' / ' + files.length;
        try {
          const result = await this.picker.load(this.folder, files[i]);
          if (result.status === 0) {
            ++copied;
            last = result.name;
          } else {
            reason = downloadError(result.status);
          }
        } catch {
          reason = '无法读取所选文件，请确认文件已下载到本机。';
        }
      }
      const message = copied === 1 ? '已导入 ' + last : '已导入 ' + copied + ' 个文件';
      await this.reload(this.folder, message);
      if (this.alive && reason.length) {
        this.error = '已导入 ' + copied + ' 个，未导入 ' + (files.length - copied) + ' 个。' + reason;
      }
    } catch {
      if (this.alive) this.error = '文件选择未完成。';
    } finally {
      if (this.alive) this.busy = '';
    }
  }

  private async exportFile(): Promise<void> {
    if (this.busy.length || !this.selected?.transferable) return;
    this.busy = '正在保存到本机…';
    this.note = '';
    this.error = '';
    try {
      const result = await this.picker.save(this.folder, this.selected);
      if (!this.alive || !result) return;
      if (result.status === 0) this.note = '已保存到本机';
      else this.error = downloadError(result.status);
    } catch {
      if (this.alive) this.error = '保存未完成，请检查保存位置和剩余空间。';
    } finally {
      if (this.alive) this.busy = '';
    }
  }

  private async extractApps(): Promise<void> {
    const item = this.selected;
    if (this.busy.length || !item || !canExtractApps(this.folder, item)) return;
    this.busy = '正在从镜像提取应用…';
    this.error = '';
    this.note = '';
    try {
      const task: DownloadTask = { action: 'extract', folder: '', name: item.name, identity: item.identity };
      const result = await mac.downloads(this.context.filesDir, task);
      if (!this.alive) return;
      if (result.status === 0) {
        await this.reload('', '已提取到 ' + item.name.slice(0, -4) + ' 文件夹。请在 Finder 中打开。');
      } else {
        this.error = extractError(result.status);
      }
    } catch {
      if (this.alive) this.error = '提取未完成，请重试。';
    } finally {
      if (this.alive) this.busy = '';
    }
  }

  private async applyChange(): Promise<void> {
    if (this.busy.length) return;
    const item = this.selected;
    let task: DownloadTask;
    const remove = this.view === View.Delete;
    if (!remove && (!this.draft.trim() || this.draft === '.' || this.draft === '..' || this.draft.includes('/'))) {
      this.error = '请输入有效名称，名称中不能包含斜杠。';
      return;
    }
    if (this.view === View.Create) {
      task = { action: 'makeFolder', folder: this.folder, name: this.draft };
    } else if (item && (remove || this.view === View.Rename)) {
      task = { action: remove ? 'remove' : 'rename', folder: this.folder, name: item.name,
        identity: item.identity, newName: this.draft };
    } else return;
    this.busy = remove ? '正在删除…' : '正在保存…';
    this.error = '';
    try {
      const result: DownloadResult = await mac.downloads(this.context.filesDir, task);
      if (!this.alive) return;
      if (result.status === 0) {
        await this.reload(this.folder, remove ? '已删除' : '已保存 ' + result.name);
      } else {
        this.error = downloadError(result.status);
      }
    } catch {
      if (this.alive) this.error = '操作未完成，请刷新后重试。';
    } finally {
      if (this.alive) this.busy = '';
    }
  }

  private open(item: DownloadEntry, menu: boolean): void {
    if (this.busy.length) return;
    if (item.folder && !menu) {
      this.reload(this.folder.length ? this.folder + '/' + item.name : item.name);
      return;
    }
    this.selected = item;
    this.edit(View.Item, item.name);
  }

  private edit(view: View, name: string): void {
    this.draft = name;
    this.error = '';
    this.note = '';
    this.view = view;
  }

  private detail(item: DownloadEntry): string {
    const label = item.folder ? '文件夹' : (item.transferable ? fileSize(item.size) : '链接或特殊文件');
    return label + '   ·   ' + new Date(item.modified).toLocaleDateString();
  }

  @Builder
  private Header() {
    Row({ space: 10 }) {
      if (this.folder.length || this.view !== View.Files) {
        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.chevron_left')).fontSize(17).fontColor([PINE])
        }.width(38).height(38).backgroundColor(SOFT).id('mac-files-back').accessibilityText('返回')
        .onClick(() => this.back())
      }
      Column({ space: 3 }) {
        Text('下载文件夹').fontSize(21).fontColor(INK).fontWeight(FontWeight.Bold)
        Text(this.folder.length ? 'Downloads / ' + this.folder.split('/').join(' / ') : 'macOS  /  Downloads')
          .fontSize(13).fontColor(DIM).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
          .id('mac-files-path')
      }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      if (this.view === View.Files) {
        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.arrow_clockwise')).fontSize(18).fontColor([PINE])
        }.width(38).height(38).backgroundColor(SOFT).id('mac-files-refresh').accessibilityText('刷新文件')
        .onClick(() => this.reload(this.folder))
      }
      Button({ type: ButtonType.Circle }) {
        SymbolGlyph($r('sys.symbol.xmark')).fontSize(16).fontColor([PINE])
      }.width(38).height(38).backgroundColor(SOFT).id('mac-files-close').accessibilityText('关闭下载文件夹')
      .onClick(() => this.onClose())
    }.width('100%').enabled(!this.busy.length)
  }

  @Builder
  private Files() {
    Row({ space: 10 }) {
      Button('从本机导入').height(44).fontSize(16).fontColor(Color.White).backgroundColor(PINE)
        .id('mac-files-import').layoutWeight(1).onClick(() => this.importFiles())
      Button('新建文件夹').height(44).fontSize(16).fontColor(PINE).backgroundColor(SOFT)
        .id('mac-files-new').layoutWeight(1).onClick(() => this.edit(View.Create, ''))
    }.width('100%').enabled(!this.busy.length)
    if (this.entries.length > 0) {
      List({ scroller: this.scroller }) {
        ForEach(this.entries, (item: DownloadEntry, index: number) => {
          ListItem() {
            Row({ space: 10 }) {
              Row({ space: 12 }) {
                SymbolGlyph(item.folder ? $r('sys.symbol.folder_fill') : $r('sys.symbol.doc'))
                  .fontColor([item.folder ? '#18765F' : DIM]).fontSize(24)
                Column({ space: 5 }) {
                  Text(item.name).fontColor(INK).fontSize(16).fontWeight(FontWeight.Medium)
                    .maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
                  Text(this.detail(item)).fontColor(DIM).fontSize(13).maxLines(1)
                }.layoutWeight(1).alignItems(HorizontalAlign.Start)
              }.layoutWeight(1).height(66).id('mac-file-row-' + index)
              .onClick(() => this.open(item, false))
              Button({ type: ButtonType.Circle }) {
                SymbolGlyph($r('sys.symbol.ellipsis_circle')).fontColor([DIM]).fontSize(20)
              }.width(40).height(40).backgroundColor(Color.Transparent)
              .id('mac-file-more-' + index).accessibilityText('操作 ' + item.name)
              .onClick(() => this.open(item, true))
            }.width('100%')
          }
        }, (item: DownloadEntry, index: number) => index + '-' + item.identity + '-' + item.name)
      }.layoutWeight(1).width('100%').id('mac-files-list').enabled(!this.busy.length)
      .divider({ strokeWidth: 1, color: '#DEE9E4', startMargin: 36 })
    } else {
      Column({ space: 12 }) {
        if (!this.busy.length && !this.error.length) {
          SymbolGlyph($r('sys.symbol.folder')).fontSize(40).fontColor([PINE])
          Text('文件夹是空的').fontColor(INK).fontSize(18).fontWeight(FontWeight.Medium)
          Text('导入文件后，在 Finder 的“下载”中打开。').fontSize(14).fontColor(DIM)
            .textAlign(TextAlign.Center)
        }
      }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
    }
  }

  @Builder
  private ItemActions(item: DownloadEntry) {
    Column({ space: 14 }) {
      SymbolGlyph(item.folder ? $r('sys.symbol.folder') : $r('sys.symbol.doc'))
        .fontSize(34).fontColor([PINE])
      Text(item.name).fontSize(18).fontColor(INK).fontWeight(FontWeight.Medium)
        .textAlign(TextAlign.Center).maxLines(4).textOverflow({ overflow: TextOverflow.Ellipsis })
      Text(this.detail(item)).fontSize(14).fontColor(DIM)
      if (canExtractApps(this.folder, item)) {
        Text('从未加密的 DMG 顶层提取应用到同名文件夹。提取后不会自动运行。')
          .fontSize(14).fontColor(DIM).textAlign(TextAlign.Center)
        Button('提取应用').id('mac-file-extract').width('100%').height(46).fontSize(16)
          .backgroundColor(PINE).onClick(() => this.extractApps())
      }
      if (item.transferable) {
        Button('保存到本机').id('mac-file-export').width('100%').height(46).fontSize(16)
          .backgroundColor(PINE).onClick(() => this.exportFile())
      } else if (item.folder) {
        Button('打开文件夹').id('mac-file-open').width('100%').height(46).fontSize(16)
          .backgroundColor(PINE).onClick(() => this.open(item, false))
      }
      Row({ space: 10 }) {
        Button('重命名').id('mac-file-rename').height(44).fontSize(16).layoutWeight(1)
          .backgroundColor(SOFT).fontColor(PINE).onClick(() => this.edit(View.Rename, item.name))
        Button('删除').id('mac-file-delete').height(44).fontSize(16).layoutWeight(1)
          .backgroundColor('#FFECE9').fontColor('#A5382B').onClick(() => this.edit(View.Delete, ''))
      }.width('100%')
    }.width('100%')
  }

  @Builder
  private Edit() {
    Column({ space: 18 }) {
      if (this.view === View.Delete) {
        Text(this.selected?.folder ? '永久删除文件夹及全部内容？' : '永久删除这个文件？')
          .fontSize(19).fontWeight(FontWeight.Bold).fontColor(INK)
        Text(this.selected?.name ?? '').fontSize(16).fontColor(DIM).maxLines(5)
          .textOverflow({ overflow: TextOverflow.Ellipsis }).textAlign(TextAlign.Center)
        Text('此操作无法撤销。').fontSize(14).fontColor('#973323')
      } else {
        Text(this.view === View.Rename ? '重命名' : '新建文件夹')
          .fontSize(19).fontWeight(FontWeight.Bold).fontColor(INK)
        TextInput({ text: this.draft, placeholder: '输入名称' }).fontSize(16).fontColor(INK)
          .id('mac-files-name').height(48).width('100%').backgroundColor('#EAF1EE')
          .onChange((value: string) => { this.draft = value; })
          .onSubmit(() => this.applyChange())
      }
      Row({ space: 10 }) {
        Button('取消').id('mac-files-cancel').fontSize(16).layoutWeight(1).height(44)
          .backgroundColor(SOFT).fontColor(PINE).onClick(() => this.back())
        Button(this.view === View.Delete ? '永久删除' : '确定')
          .id('mac-files-confirm').fontSize(16).height(44).layoutWeight(1)
          .backgroundColor(this.view === View.Delete ? '#AE3828' : PINE)
          .onClick(() => this.applyChange())
      }.width('100%')
    }.width('100%')
  }

  build() {
    Stack() {
      Row().width('100%').height('100%').backgroundColor('#66061210')
        .onClick(() => { if (!this.busy.length) this.onClose(); })
      Column({ space: 16 }) {
        this.Header()
        if (this.view === View.Files) {
          this.Files()
        } else {
          Scroll() {
            if (this.view === View.Item && this.selected) {
              this.ItemActions(this.selected)
            } else {
              this.Edit()
            }
          }.layoutWeight(1).width('100%').enabled(!this.busy.length)
        }
        Row({ space: 10 }) {
          if (this.busy.length) {
            LoadingProgress().color(PINE).height(22).width(22)
          }
          Text(this.busy || this.error || this.note ||
            (this.view === View.Files ? '共 ' + this.entries.length + ' 项，同名文件会自动编号。' : ''))
            .id('mac-files-status').layoutWeight(1).maxLines(3).textOverflow({ overflow: TextOverflow.Ellipsis })
            .fontSize(14).lineHeight(21).fontColor(this.error.length ? '#973323' : DIM)
        }.width('100%').constraintSize({ minHeight: 22 })
      }.padding(22).width('92%').height('88%').constraintSize({ maxWidth: 580, maxHeight: 590 })
      .backgroundColor('#FAFCFB').borderRadius(24).id('mac-files')
      .onKeyEvent((ev: KeyEvent): boolean => {
        if (ev.keyCode !== KeyCode.KEYCODE_ESCAPE) return false;
        if (ev.type === KeyType.Down) this.back();
        return true;
      })
    }.width('100%').height('100%').hitTestBehavior(HitTestMode.BLOCK_HIERARCHY)
  }
}
