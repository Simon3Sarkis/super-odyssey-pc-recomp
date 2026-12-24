"""Real C settings/mod-loader tests. No game assets are distributed with the tests.

make test-localization builds tools/test_localization.c with the runtime and passes
the executable as the first argument.
Optional: PTBR_TEST_ROMFS points to the separately obtained official v1.1 romfs,
AR_TEST_MOD to the Arabic_Hesham folder of the Arabic translation's package.
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

FIXTURE = str(Path(sys.argv.pop(1)).resolve())
PACKAGE = os.environ.get('PTBR_TEST_ROMFS')
ARABIC = os.environ.get('AR_TEST_MOD')
FILES = ('LayoutData/FontData.szs', 'MessageData/LayoutMessage.szs',
         'MessageData/StageMessage.szs', 'MessageData/SystemMessage.szs')
MISSING, READY, DISABLED, INCOMPLETE, CONFLICT, CODE, GAME, OTHER_VERSION = range(8)
GAME_141, GAME_100 = 'B424BE150A8E7D78', '3CA12DFAAF9C82DA'  # main's build ids (the first 8 bytes)


class SettingsCase(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.ini = self.root / 'settings.ini'
        self.ini.write_text('language = pt-BR\n', encoding='utf-8')

    def run_settings(self, *actions):  # (what is done in the menu: tools/test_localization.c)
        env = dict(os.environ, ODYSSEY_SETTINGS=str(self.ini))
        result = subprocess.run([FIXTURE, *actions], cwd=self.root, env=env, capture_output=True,
                                text=True, encoding='utf-8', timeout=15, check=True)
        return json.loads(result.stdout)


class LocalizationTests(SettingsCase):
    def install(self, name='Translation', layout='romfs'):
        if not PACKAGE:
            self.skipTest('PTBR_TEST_ROMFS not supplied; private translation assets required')
        dest = self.root / 'mods' / name / layout
        shutil.copytree(PACKAGE, dest)
        return dest

    def test_missing_translation_retains_preference_across_restart(self):
        first = self.run_settings()
        self.assertEqual(first['status'], MISSING)
        self.assertEqual(first['code'], 'en-US')
        self.assertEqual(first['language'], 12)
        self.assertEqual(first['name'], 'Português (Brasil)')
        self.assertEqual(first, self.run_settings())
        self.assertIn('language = pt-BR', self.ini.read_text())

    def test_original_languages_and_invalid_value_round_trip(self):
        for code in ('auto', 'ja', 'en-US', 'es', 'fr', 'de', 'it', 'nl', 'ru', 'ko', 'zh-CN', 'zh-TW',
                     'pt-BR', 'es-419', 'ar', 'invalid'):
            with self.subTest(code=code):
                self.ini.write_text(f'language = {code}\n')
                first = self.run_settings()
                self.assertEqual(first, self.run_settings())
                expected = 'auto' if code == 'invalid' else code
                self.assertIn(f'language = {expected}\n', self.ini.read_text())

    def test_game_and_menu_language_preferences_are_independent(self):
        for menu in ('auto', 'en', 'ko'):
            for game in ('pt-BR', 'ar', 'ja', 'en-US'):
                with self.subTest(menu=menu, game=game):
                    self.ini.write_text(f'language = {game}\nmenu_language = {menu}\n')
                    first = self.run_settings()
                    self.assertEqual(first, self.run_settings())
                    self.assertIn(f'language = {game}\n', self.ini.read_text())
                    saved = 'en-US' if menu == 'en' else menu  # (an earlier version's value)
                    self.assertIn(f'menu_language = {saved}\n', self.ini.read_text())
                    self.assertEqual(first['code'], 'en-US' if game in ('pt-BR', 'ar') else game)

    def test_unrelated_mod_and_fake_english_files_are_not_translation(self):
        root = self.root / 'mods/JumpManClub Brasil/romfs/LocalizedData/USen'
        for file in FILES:
            path = root / file
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'Unrelated synthetic test data')
        result = self.run_settings()
        self.assertEqual(result['status'], MISSING)
        self.assertEqual(result['files'], 4)

    def test_other_title_id_is_ignored(self):
        path = self.root / 'mods/Other/atmosphere/contents/0100000000000001/romfs/example'
        path.parent.mkdir(parents=True)
        path.write_bytes(b'Synthetic')
        self.assertEqual(self.run_settings()['mods'], 0)

    def test_disabled_unrelated_mod_survives_save(self):
        path = self.root / 'mods/Other/romfs/example'
        path.parent.mkdir(parents=True)
        path.write_bytes(b'Synthetic')
        self.ini.write_text('language = pt-BR\nmod_off = Other/romfs\nvolume = 0.42\n')
        result = self.run_settings()
        self.assertEqual(result['files'], 0)
        self.assertEqual(result, self.run_settings())
        self.assertIn('mod_off = Other/romfs', self.ini.read_text())
        self.assertIn('volume = 0.42', self.ini.read_text())

    def test_official_package_and_atmosphere_layout(self):
        self.install(layout='atmosphere/contents/0100000000010000/romfs')
        first = self.run_settings()
        self.assertEqual(first['status'], READY)
        self.assertEqual(first['code'], 'en-US')
        self.assertEqual(first['files'], 4)
        self.assertEqual(first, self.run_settings())

    def test_missing_font_is_incomplete(self):
        dest = self.install()
        (dest / 'LocalizedData/USen/LayoutData/FontData.szs').unlink()
        self.assertEqual(self.run_settings()['status'], INCOMPLETE)

    def test_modified_and_truncated_assets_are_rejected(self):
        dest = self.install()
        path = dest / 'LocalizedData/USen/MessageData/StageMessage.szs'
        original = path.read_bytes()
        for data in (original[:-1], original + b'x', bytes([original[0] ^ 1]) + original[1:]):
            with self.subTest(size=len(data)):
                path.write_bytes(data)
                self.assertEqual(self.run_settings()['status'], INCOMPLETE)

    def test_disabled_translation_and_reenable(self):
        self.install()
        self.ini.write_text('language = pt-BR\nmod_off = Translation/romfs\n')
        first = self.run_settings()
        self.assertEqual(first['status'], DISABLED)
        self.assertEqual(first, self.run_settings())
        self.ini.write_text('language = pt-BR\n')
        self.assertEqual(self.run_settings()['status'], READY)

    def test_higher_priority_conflict_and_lower_priority_nonconflict(self):
        self.install()
        path = self.root / 'mods/A-conflict/romfs/LocalizedData/USen/MessageData/StageMessage.szs'
        path.parent.mkdir(parents=True)
        path.write_bytes(b'Synthetic conflicting replacement')
        self.assertEqual(self.run_settings()['status'], CONFLICT)
        (self.root / 'mods/A-conflict').rename(self.root / 'mods/Z-conflict')
        self.assertEqual(self.run_settings()['status'], READY)

    def test_code_patches_report_unsupported(self):
        dest = self.install()
        path = dest.parent / 'exefs/patch.ips'
        path.parent.mkdir()
        path.write_bytes(b'Synthetic unsupported code patch')
        self.assertEqual(self.run_settings()['status'], CODE)

    def test_case_insensitive_romfs_paths(self):
        dest = self.install()
        for folder in ('LocalizedData/USen/MessageData', 'LocalizedData/USen/LayoutData'):
            for path in (dest / folder).iterdir():
                path.rename(path.with_name('temporary-name'))
                path.with_name('temporary-name').rename(path.with_name(path.name.upper()))
        self.assertEqual(self.run_settings()['status'], READY)


class ArabicTests(SettingsCase):
    """The Arabic translation: 24 files, one of them the .ips its text direction needs, for game 1.4.1 only."""

    def setUp(self):
        super().setUp()
        self.ini.write_text('language = ar\n', encoding='utf-8')

    def install(self, name='Arabic_Hesham'):
        if not ARABIC:
            self.skipTest('AR_TEST_MOD not supplied; private translation assets required')
        return Path(shutil.copytree(ARABIC, self.root / 'mods' / name))

    def game(self, build_id):
        main = self.root / 'extracted/exefs/main'
        main.parent.mkdir(parents=True, exist_ok=True)
        main.write_bytes(b'NSO0' + bytes(0x3c) + bytes.fromhex(build_id) + bytes(0x100))

    def status(self):
        return self.run_settings()['status']

    def test_missing_translation_uses_the_english_slot(self):
        first = self.run_settings()
        self.assertEqual((first['status'], first['usable'], first['language']), (MISSING, 0, 14))
        self.assertEqual((first['code'], first['name']), ('en-US', 'Arabic'))
        self.assertEqual(first, self.run_settings())
        self.assertIn('language = ar\n', self.ini.read_text())

    def test_arabic_is_not_a_menu_language(self):
        self.ini.write_text('language = ja\nmenu_language = ar\n')
        self.run_settings()
        self.assertIn('menu_language = auto\n', self.ini.read_text())

    def test_other_game_version_is_refused(self):
        self.game(GAME_100)
        first = self.run_settings()
        self.assertEqual((first['status'], first['usable']), (GAME, 0))
        self.assertIn('1.4.1', first['message'])
        self.game(GAME_141)
        self.assertEqual(self.status(), MISSING)

    def test_installed_translation_on_other_game_version(self):
        self.install()
        self.game(GAME_141)
        self.assertEqual(self.status(), READY)
        self.game(GAME_100)
        self.assertEqual(self.status(), GAME)

    def test_package_with_its_patch_is_ready_under_any_name(self):
        for name in ('Arabic_Hesham', 'My Arabic'):
            with self.subTest(name=name):
                folder = self.install(name)
                first = self.run_settings()
                self.assertEqual((first['status'], first['usable'], first['mods'], first['code']), (READY, 1, 1, 'en-US'))
                shutil.rmtree(folder)

    def test_atmosphere_layout(self):
        folder = self.install('Package')
        contents = self.root / 'mods/Package/atmosphere/contents/0100000000010000'
        contents.mkdir(parents=True)
        for part in ('romfs', 'exefs'):
            (folder / part).rename(contents / part)
        self.assertEqual(self.status(), READY)

    def test_missing_patch_or_file_is_incomplete(self):
        for path in ('exefs', 'romfs/LayoutData/TalkMessage.szs'):
            with self.subTest(path=path):
                folder = self.install()
                shutil.rmtree(folder / path) if path == 'exefs' else (folder / path).unlink()
                self.assertEqual(self.status(), INCOMPLETE)
                shutil.rmtree(folder)

    def test_other_release_in_its_own_folder_is_used(self):
        folder = self.install()
        text = folder / 'romfs/LocalizedData/USen/MessageData/StageMessage.szs'
        text.write_bytes(text.read_bytes() + b'newer')
        first = self.run_settings()
        self.assertEqual((first['status'], first['usable']), (OTHER_VERSION, 1))
        folder.rename(self.root / 'mods/Something else')
        self.assertEqual(self.status(), INCOMPLETE)

    def test_disabled_translation(self):
        self.install()
        self.ini.write_text('language = ar\nmod_off = Arabic_Hesham/romfs\n')
        self.assertEqual(self.status(), DISABLED)

    def test_patch_of_the_same_name_in_another_mod_is_no_conflict(self):
        folder = self.install()
        patch = next((folder / 'exefs').iterdir()).name
        other = self.root / 'mods/A first/exefs'
        other.mkdir(parents=True)
        (other / patch).write_bytes(b'Synthetic patch')
        self.assertEqual(self.status(), READY)

    def test_game_file_in_an_earlier_mod_is_a_conflict(self):
        self.install()
        path = self.root / 'mods/A first/romfs/LayoutData/TalkMessage.szs'
        path.parent.mkdir(parents=True)
        path.write_bytes(b'Synthetic conflicting replacement')
        self.assertEqual(self.status(), CONFLICT)
        (self.root / 'mods/A first').rename(self.root / 'mods/Z last')
        self.assertEqual(self.status(), READY)


class ArabicSwitchTests(SettingsCase):
    """System > Language and the Arabic translation's mod: off when Arabic is left, on when it is chosen again. With a
    made-up package (its file names, which the app takes for another release of it) - with the real one too, when given."""
    MOD = 'Arabic_Hesham/romfs'
    OFF = f'mod_off = {MOD}\n'

    def setUp(self):
        super().setUp()
        self.package('Arabic_Hesham')

    def package(self, name):
        source = (Path(__file__).parent.parent / 'runtime/localization.c').read_text(encoding='utf-8')
        files = re.search(r'ar_files\[\] = \{(.*?)\n\};', source, re.S)[1]
        for path in re.findall(r'\{"([^"]+)"', files):
            self.file(f'{name}/{path}')

    def file(self, path):
        path = self.root / 'mods' / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b'Synthetic')

    def play(self, *actions, start=None):
        """One start of the game with these menu actions; its state, and (language, mod off) as saved."""
        if start is not None:
            self.ini.write_text(start, encoding='utf-8')
        state = self.run_settings(*actions)
        saved = self.ini.read_text(encoding='utf-8')
        return state, (re.search(r'^language = (.*)$', saved, re.M)[1], self.OFF in saved)

    def test_leaving_arabic_and_choosing_it_again(self):
        for other in ('en-US', 'auto', 'fr'):
            with self.subTest(other=other):
                state, saved = self.play(f'language={other}', start='language = ar\n')
                self.assertEqual(saved, (other, True))
                self.assertEqual((state['changed'], state['rebuild']), (1, 1))
                state, saved = self.play()  # restarted
                self.assertEqual((saved, state['files'], state['rebuild']), ((other, True), 0, 0))
                state, saved = self.play('language=ar')
                self.assertEqual((saved, state['usable'], state['rebuild']), (('ar', False), 1, 1))
                state, saved = self.play()
                self.assertEqual((saved, state['usable']), (('ar', False), 1))
                self.assertGreater(state['files'], 0)

    def test_added_by_hand_and_arabic_never_chosen(self):
        for off in ('', self.OFF):
            for first, then in (('auto', 'en-US'), ('en-US', 'fr'), ('fr', 'auto')):
                with self.subTest(off=off, first=first):
                    state, saved = self.play(f'language={then}', start=f'language = {first}\n{off}')
                    self.assertEqual((saved, state['changed']), ((then, bool(off)), 0))

    def test_switched_in_mods_by_the_player(self):
        _, saved = self.play(f'{self.MOD}=off', start='language = ar\n')
        self.assertEqual(saved, ('ar', True))
        _, saved = self.play('language=en-US')
        self.assertEqual(saved, ('en-US', True))
        _, saved = self.play(f'{self.MOD}=on')  # on with English: as they set it, for other languages too
        self.assertEqual(saved, ('en-US', False))
        _, saved = self.play('language=ja')
        self.assertEqual(saved, ('ja', False))

    def test_undone_before_a_restart(self):
        state, saved = self.play('language=en-US', 'language=ar', start='language = ar\n')
        self.assertEqual((saved, state['changed'], state['rebuild']), (('ar', False), 0, 0))
        state, saved = self.play('language=ar', 'language=en-US', start=f'language = en-US\n{self.OFF}')
        self.assertEqual((saved, state['changed'], state['rebuild']), (('en-US', True), 0, 0))
        # (on already when Arabic was chosen: the player's, on again)
        for between in ((), ('language=fr',), ('language=fr', 'language=ar')):
            with self.subTest(between=between):
                state, saved = self.play('language=ar', *between, 'language=auto', start='language = auto\n')
                self.assertEqual((saved, state['changed'], state['rebuild']), (('auto', False), 0, 0))
        _, saved = self.play('language=ar', 'language=fr', start='language = auto\n')
        self.assertEqual(saved, ('fr', True))

    def test_other_mods_stay_as_they_are(self):
        self.file('Other/romfs/example')
        self.file('Quiet/romfs/example')
        quiet = 'mod_off = Quiet/romfs\n'
        self.play('language=en-US', start=f'language = ar\n{quiet}')
        saved = self.ini.read_text()
        self.assertEqual((saved.count('mod_off'), quiet in saved, self.OFF in saved), (2, True, True))
        self.play('language=ar')
        saved = self.ini.read_text()
        self.assertEqual((saved.count('mod_off'), quiet in saved), (1, True))

    def test_not_switched_on_under_a_conflicting_mod(self):
        self.file('A first/romfs/LayoutData/TalkMessage.szs')
        state, saved = self.play('language=ar', start=f'language = en-US\n{self.OFF}')
        self.assertEqual((saved, state['changed']), (('en-US', True), 0))

    def test_every_copy_goes_off(self):
        self.package('Arabic_Hesham/atmosphere/contents/0100000000010000')
        self.play('language=en-US', start='language = ar\n')
        state, _ = self.play()
        self.assertEqual((state['mods'], state['files']), (2, 0))

    def test_incomplete_copy(self):
        (self.root / 'mods/Arabic_Hesham/romfs/LayoutData/TalkMessage.szs').unlink()
        _, saved = self.play('language=en-US', start='language = ar\n')
        self.assertEqual(saved, ('en-US', True))
        state, saved = self.play('language=ar')
        self.assertEqual((saved, state['changed']), (('en-US', True), 0))
        state, _ = self.play(start=f'language = ar\n{self.OFF}')
        self.assertEqual(state['status'], INCOMPLETE)

    def test_downloaded_in_this_session(self):
        shutil.rmtree(self.root / 'mods/Arabic_Hesham')
        _, saved = self.play('installed=ar', 'language=en-US', start='language = en-US\n')
        self.assertEqual(saved, ('en-US', True))
        _, saved = self.play('installed=ar', 'language=en-US', 'language=ar', start='language = en-US\n')
        self.assertEqual(saved, ('ar', False))

    def test_question_for_brazilian_portuguese_cancelled(self):
        state, saved = self.play('language=pt-BR', start='language = ar\n')
        self.assertEqual((saved, state['changed']), (('ar', False), 0))

    def test_real_package_under_another_name(self):
        if not ARABIC:
            self.skipTest('AR_TEST_MOD not supplied; private translation assets required')
        shutil.rmtree(self.root / 'mods/Arabic_Hesham')
        shutil.copytree(ARABIC, self.root / 'mods/My Arabic')
        off = 'mod_off = My Arabic/romfs\n'
        self.play('language=en-US', start='language = ar\n')
        self.assertIn(off, self.ini.read_text())
        state, _ = self.play('language=ar')
        self.assertEqual((state['status'], off in self.ini.read_text()), (READY, False))

    def test_brazilian_portuguese_stays_as_it_was(self):
        if not PACKAGE:
            self.skipTest('PTBR_TEST_ROMFS not supplied; private translation assets required')
        shutil.rmtree(self.root / 'mods/Arabic_Hesham')
        shutil.copytree(PACKAGE, self.root / 'mods/Translation/romfs')
        self.play('language=en-US', start='language = pt-BR\n')
        self.assertNotIn('mod_off', self.ini.read_text())


if __name__ == '__main__':
    unittest.main()
